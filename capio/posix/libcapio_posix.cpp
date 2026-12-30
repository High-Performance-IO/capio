/**
 * @file libcapio_posix.cpp
 * @brief Shared-library entry points, memory-mapping wrappers, and Interceptor implementation.
 *
 * Implements Interceptor, non-intercepted mmap/munmap C wrappers used during bootstrap, and the
 * load-time library constructor init() that sets up CAPIO POSIX interception.
 */

#include <array>
#include <cerrno>
#include <iostream>
#include <memory>
#include <string>
#include <typeinfo>

#include <cxxabi.h>
#include <libsyscall_intercept_hook_point.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/syscall.h>

#include "common/syscall.hpp"

#include "syscall/capio_syscall_adapter.hpp"
#include "syscall/interceptor.hpp"

#include "utils/client_requests.hpp"
#include "utils/common.hpp"
#include "utils/kernel.hpp"
#include "utils/path_resolver.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

#ifdef CAPIO_LOG
#include "syscallnames.h"
#endif

// These C linkage wrappers are required because the dynamic loader calls the symbols directly.
// Going through libc would re-enter libsyscall_intercept while CAPIO is creating its first queues.

/**
 * @brief Map memory without re-entering libsyscall_intercept.
 *
 * @param address the requested address, or nullptr
 * @param length the length of the mapping
 * @param protection the memory protection
 * @param flags the mapping flags
 * @param fd the backing file descriptor, or -1 for anonymous memory
 * @param offset the offset in the backing file
 * @return the mapped address, or MAP_FAILED with errno set
 */
extern "C" void *mmap(void *address, size_t length, int protection, int flags, int fd,
                      off_t offset) noexcept {
    const long result = Kernel::mmap(address, length, protection, flags, fd, offset);
    if (result < 0 && result >= -4095) {
        errno = static_cast<int>(-result);
        return MAP_FAILED;
    }
    return reinterpret_cast<void *>(result);
}

/**
 * @brief Unmap memory without re-entering libsyscall_intercept.
 *
 * @param address the address of the mapping
 * @param length the length of the mapping
 * @return zero on success, or -1 with errno set
 */
extern "C" int munmap(void *address, size_t length) noexcept {
    const long result = Kernel::munmap(address, length);
    if (result < 0 && result >= -4095) {
        errno = static_cast<int>(-result);
        return -1;
    }
    return 0;
}

std::string Interceptor::demangledName(const std::exception &exception) {
    int status;
    const char *mangled = typeid(exception).name();
    std::unique_ptr<char, void (*)(void *)> demangled(
        abi::__cxa_demangle(mangled, nullptr, nullptr, &status), std::free);
    return status == 0 ? demangled.get() : mangled;
}

void Interceptor::reportException(const std::exception &exception, const long syscall_number,
                                  const long arg0, const long arg1, const long arg2,
                                  const long arg3, const long arg4, const long arg5) {
    std::cout << std::endl
              << "~~~~~~~~~~~~~~[\033[31mlibcapio_posix.so: FATAL EXCEPTION\033[0m]~~~~~~~~~~~~~~"
              << std::endl
              << "|  Exception thrown while handling:" << std::endl
              << "|  syscall(" << syscall_number << ", arg0:" << arg0 << ", arg1:" << arg1
              << ", arg2:" << arg2 << ", arg3:" << arg3 << ", arg4:" << arg4 << ", arg5: " << arg5
              << ")" << std::endl
              << "|  TID of offending thread: " << ThreadContext::currentTid() << std::endl
              << "|  PID of offending thread: " << Kernel::getpid() << std::endl
              << "|  PPID of offending thread: " << Kernel::getppid() << std::endl
              << "|  " << std::endl
              << "|  `" << demangledName(exception) << ": " << exception.what() << std::endl
              << "|" << std::endl
              << "~~~~~~~~~~~~~~[\033[31mlibcapio_posix.so: FATAL EXCEPTION\033[0m]~~~~~~~~~~~~~~"
              << std::endl
              << std::endl;
}

int Interceptor::hook(long syscall_number, long arg0, long arg1, long arg2, long arg3, long arg4,
                      long arg5, long *result) {
    static constexpr auto syscallTable = CapioSyscallAdapter::buildSyscallTable();

#ifdef SYS_futex
    /*
     * Old glibc versions call the SYS_futex syscall when accessing a thread_local
     * variable. This behavior causes an infinite recursion when checking the
     * syscall_no_intercept_flag.
     */
    if (syscall_number == SYS_futex) {
        return 1;
    }
#endif

    // If the flag is set to true, CAPIO will not
    // intercept the system calls
    if (syscall_no_intercept_flag) {
        return 1;
    }

    // A thread started before libcapio was initialized (e.g. by the constructor of another
    // library, as UCX does with its fuse thread) never went through the clone hook, so it has no
    // caches and no connection to the server. Only such a thread gets past this test, once.
    // Its exit has nothing to clean up. Any other system call sets it up as the constructor does
    // for the main thread, without waiting: no clone request announced it to the server. While it
    // is set up, its own system calls (malloc's, for instance) go to the kernel, through
    // syscall_no_intercept_flag.
    // Before the log of the hook: the logger of a thread issues its system calls through the
    // handler set here before ThreadContext::initialize. Until then it uses libc's syscall(), which
    // comes back here, and logs again, until the stack is gone.
    const bool set_up_now = thread_context == nullptr;
    if (set_up_now) {
        if (syscall_number == SYS_exit || syscall_number == SYS_exit_group) {
            return 1;
        }
        SET_CALF_SYSCALL_HANDLER(syscall_no_intercept);
        ThreadContext::initialize();
    }

    // Only around the creation of a process: a forked child becomes a client at its first system
    // call that CAPIO handles, and a vfork or posix_spawn child never does (see ThreadContext)
    if (ThreadContext::isCreatingProcess()) {
        const bool handled =
            static_cast<unsigned long>(syscall_number) < CapioSyscallAdapter::tableSize &&
            !CapioSyscallAdapter::isNotHandled(syscallTable[syscall_number]);
        if (!ThreadContext::settle(handled, CapioProcess::createsProcess(syscall_number, arg0))) {
            return 1;
        }
    }

    START_LOG(ThreadContext::currentTid(), "call(syscall_number=%ld, syscall_name=%s)",
              syscall_number, sys_num_to_string(syscall_number).c_str());
    DBG(ThreadContext::currentTid(), [&] {
        if (set_up_now) {
            LOG("Thread not initialized by libcapio: initialized it");
        }
    }());

    // A number outside the table is left to the kernel. As unsigned, a negative one is past the end
    // of the table too
    if (static_cast<unsigned long>(syscall_number) >= CapioSyscallAdapter::tableSize) {
        return 1;
    }

    try {
        // What syscall_intercept expects: 0 and the result for a call that was handled, 1 for one
        // that the kernel must run
        const CPResult_t res = syscallTable[syscall_number](arg0, arg1, arg2, arg3, arg4, arg5);
        if (!res) {
            LOG("The kernel runs the call");
            return 1;
        }
        LOG("Handled by CAPIO with result %ld", *res);
        *result = *res;
        return 0;
    } catch (const std::exception &exception) {
        syscall_no_intercept_flag = true;
        reportException(exception, syscall_number, arg0, arg1, arg2, arg3, arg4, arg5);
        exit(EXIT_FAILURE);
    }
}

void Interceptor::cloneChild() {
    SET_CALF_SYSCALL_HANDLER(syscall_no_intercept);
    ThreadContext::cloneChild();
}

/**
 * @brief Load-time constructor that initializes the CAPIO POSIX interception library.
 *
 * Kept as a free function because the dynamic loader invokes it via __attribute__((constructor)).
 * Configures the CALF syscall handler, returns early without installing hooks when CAPIO_DIR is
 * unset, initializes ProcessState and the main thread's ThreadContext, re-registers inherited
 * descriptors in the FS variant, reports close-on-exec descriptors closed across execve, registers
 * the libsyscall_intercept hooks, and enables logging.
 */
static __attribute__((constructor)) void init() {
    SET_CALF_SYSCALL_HANDLER(syscall_no_intercept);

    // Without CAPIO_DIR, CAPIO is off: no server, no hooks
    if (PathResolver::capioDir().empty()) {
        return;
    }

    FileDescriptorTable::protectAcrossFork();
    // with the descriptors of the program before an exec, if any. Never deleted: system calls are
    // made until the process ends
    process_state = new ProcessState(ThreadContext::currentTid());
    fd_table      = &process_state->getFdTable();
    ThreadContext::initialize();
    FS_MODE({
        // The program after an exec, e.g. the child of a fork, writes the files it got too
        for (const int fd : fd_table->fds()) {
            struct stat info{};
            const bool writes = (fd_table->flags(fd) & O_ACCMODE) != O_RDONLY &&
                                Kernel::fstat(fd, &info) == 0 && !S_ISDIR(info.st_mode);
            client_requests->createFs(fd_table->path(fd), fd,
                                      writes ? CAPIO_FS_PRODUCED_IF_NO_PRODUCER
                                             : CAPIO_FS_NOT_PRODUCED);
        }
    })
    // The descriptors that an exec closed (close-on-exec). Counted only now, so that a failed exec
    // closes nothing: the server still has them, as the process is the same
    for (const int fd : fd_table->closedByExec()) {
        client_requests->close(fd);
    }

    intercept_hook_point_clone_child  = Interceptor::cloneChild;
    intercept_hook_point_clone_parent = ThreadContext::cloneParent;
    intercept_hook_point              = Interceptor::hook;

    ENABLE_LOGGER();
}
