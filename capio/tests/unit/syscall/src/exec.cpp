#include <gtest/gtest.h>

#include <csignal>
#include <filesystem>
#include <spawn.h>
#include <string>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "helpers.hpp"

/*
 * execve keeps the tid, so the program registers again with the server under the same one. A
 * second exec used to leave the client and the server on different response buffers, and the
 * client waited forever.
 */
TEST(SystemCallTest, TestChainedExec) {
    constexpr int TIMEOUT_MS = 10000;
    constexpr int STEP_MS    = 10;

    char name[] = "bash", norc[] = "--norc", opt[] = "-c";
    char command[] = "exec bash --norc -c 'exec bash --norc -c \"exec bash --norc -c :\"'";
    char *args[]   = {name, norc, opt, command, nullptr};

    // The raw syscall, as in main.cpp. fork() holds the malloc lock and the clone hook allocates
    // in the child, and after posix_spawn the child's hook has replaced this thread's queues.
#ifdef SYS_fork
    const auto pid = static_cast<pid_t>(syscall(SYS_fork));
#else
    const auto pid = static_cast<pid_t>(syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0));
#endif
    ASSERT_GE(pid, 0);
    if (pid == 0) {
        execvp(name, args);
        _exit(127);
    }

    int status = 0;
    pid_t done = 0;
    for (int waited = 0; waited < TIMEOUT_MS && done == 0; waited += STEP_MS) {
        done = waitpid(pid, &status, WNOHANG);
        usleep(STEP_MS * 1000);
    }
    if (done == 0) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        FAIL() << "chained exec did not terminate";
    }
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST(SystemCallTest, TestCloseOnExecDescriptorsAreClosedByExec) {
    const int status = run_in_child([] {
        const int fd = open("exec_cloexec", O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
        if (fd < 0) {
            return 90;
        }
        // Exits 0 only if fd is not the file in the new program. The number itself may be open
        // again: the new program's libcapio can reuse it, e.g. for its log
        const std::string command =
            "[ /proc/self/fd/" + std::to_string(fd) + " -ef exec_cloexec ] && exit 1; exit 0";
        execlp("bash", "bash", "--norc", "-c", command.c_str(), nullptr);
        return 91;
    });
    EXPECT_EQ(status, 0);
    EXPECT_EQ(unlink("exec_cloexec"), 0);
}

TEST(SystemCallTest, TestExecFromAnotherThreadKeepsTheDescriptors) {
    write_file("exec_thread", "AB");
    const int status = run_in_child([] {
        const int fd = open("exec_thread", O_RDONLY);
        if (fd < 0) {
            return 90;
        }
        std::thread([fd] {
            const std::string command =
                "read -r line <&" + std::to_string(fd) + "; [ \"$line\" = AB ]";
            execlp("bash", "bash", "--norc", "-c", command.c_str(), nullptr);
            _exit(91);
        }).join();
        return 92;
    });
    EXPECT_EQ(status, 0);
    EXPECT_EQ(unlink("exec_thread"), 0);
}

TEST(SystemCallTest, TestFcntlSetfdClosesTheDescriptorAtExec) {
    const int status = run_in_child([] {
        const int fd = open("exec_setfd", O_CREAT | O_WRONLY | O_TRUNC, 0600);
        if (fd < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) != 0 || write(fd, "AB", 2) != 2) {
            return 90;
        }
        const std::string command =
            "[ /proc/self/fd/" + std::to_string(fd) + " -ef exec_setfd ] && exit 1; exit 0";
        execlp("bash", "bash", "--norc", "-c", command.c_str(), nullptr);
        return 91;
    });
    EXPECT_EQ(status, 0);
    // What was written before the exec is in the file
    EXPECT_EQ(read_file("exec_setfd"), "AB");
    EXPECT_EQ(unlink("exec_setfd"), 0);
}

// The server removes the queues of a client that exits (#319)
TEST(SystemCallTest, TestAnExitedClientLeavesNoSharedMemory) {
    constexpr int TIMEOUT_MS = 5000;
    constexpr int STEP_MS    = 10;

    pid_t child      = 0;
    const int status = run_in_child(
        [] {
            write_file("exec_shm", "AB");
            return read_file("exec_shm") == "AB" ? 0 : 1;
        },
        &child);
    EXPECT_EQ(status, 0);

    // The queues of a thread end with its id. The server removes them once it reads the exit.
    const std::string suffix = "_" + std::to_string(child);
    std::vector<std::string> left;
    for (int waited = 0; waited < TIMEOUT_MS; waited += STEP_MS) {
        left.clear();
        for (const auto &entry : std::filesystem::directory_iterator("/dev/shm")) {
            const std::string name = entry.path().filename();
            if (name.size() > suffix.size() &&
                name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
                left.push_back(name);
            }
        }
        if (left.empty()) {
            break;
        }
        usleep(STEP_MS * 1000);
    }
    EXPECT_TRUE(left.empty()) << left.front();
    EXPECT_EQ(unlink("exec_shm"), 0);
}

/*
 * fork() holds the malloc lock while the child is created. A program that has started a thread
 * locks it for real, and the child must not allocate before fork() returns it.
 */
TEST(SystemCallTest, TestForkAfterAThreadDoesNotHang) {
    const int status = run_in_child([] {
        std::thread([] {}).join();
        const pid_t child = fork();
        if (child == 0) {
            write_file("fork_thread", "B");
            _exit(0);
        }
        int wstatus      = 0;
        const bool ended = child > 0 && waitpid(child, &wstatus, 0) == child;
        return ended && WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0 ? 0 : 1;
    });
    EXPECT_EQ(status, 0);
    EXPECT_EQ(read_file("fork_thread"), "B");
    EXPECT_EQ(unlink("fork_thread"), 0);
}

/*
 * A forked child reads a descriptor it inherited before its parent has told the server about it: it
 * must wait for that. A tracer holds the parent at the end of its clone, before the hook of CAPIO,
 * and lets only the child run for a while.
 */
TEST(SystemCallTest, TestAForkedChildWaitsUntilTheServerKnowsItsFiles) {
    write_file("fork_early", "AB");
    const int status = run_in_child([] {
        const auto parent = static_cast<pid_t>(syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0));
        if (parent == 0) {
            const int fd = open("fork_early", O_RDONLY);
            if (fd < 0 || ptrace(PTRACE_TRACEME, 0, nullptr, nullptr) != 0) {
                _exit(90);
            }
            kill(getpid(), SIGSTOP); // the tracer sets its options
            const auto child = static_cast<pid_t>(syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0));
            if (child == 0) {
                char data[2]{};
                _exit(read(fd, data, 2) == 2 && data[0] == 'A' && data[1] == 'B' ? 0 : 91);
            }
            int wstatus = 0;
            _exit(waitpid(child, &wstatus, 0) == child && WIFEXITED(wstatus) ? WEXITSTATUS(wstatus)
                                                                             : 92);
        }

        int wstatus         = 0;
        unsigned long child = 0;
        if (waitpid(parent, &wstatus, 0) != parent || !WIFSTOPPED(wstatus)) {
            return 93;
        }
        if (ptrace(PTRACE_SETOPTIONS, parent, nullptr, PTRACE_O_TRACEFORK | PTRACE_O_EXITKILL) !=
                0 ||
            ptrace(PTRACE_CONT, parent, nullptr, nullptr) != 0 ||
            waitpid(parent, &wstatus, 0) != parent ||
            wstatus >> 8 != (SIGTRAP | (PTRACE_EVENT_FORK << 8)) ||
            ptrace(PTRACE_GETEVENTMSG, parent, nullptr, &child) != 0) {
            return 94;
        }
        // The child starts traced and stopped too
        if (waitpid(static_cast<pid_t>(child), &wstatus, __WALL) != static_cast<pid_t>(child) ||
            ptrace(PTRACE_DETACH, static_cast<pid_t>(child), nullptr, nullptr) != 0) {
            return 95;
        }
        usleep(200 * 1000);
        if (ptrace(PTRACE_DETACH, parent, nullptr, nullptr) != 0 ||
            waitpid(parent, &wstatus, 0) != parent || !WIFEXITED(wstatus)) {
            return 96;
        }
        return WEXITSTATUS(wstatus);
    });
    EXPECT_EQ(status, 0);
    EXPECT_EQ(unlink("fork_early"), 0);
}

/*
 * The child of posix_spawn runs in the memory of its parent, its thread-local variables included,
 * until it execs. It must not set itself up as a client there: the parent would lose its queues.
 */
TEST(SystemCallTest, TestPosixSpawnDoesNotBreakTheParent) {
    const int status = run_in_child([] {
        pid_t child;
        char program[] = "true";
        char *args[]   = {program, nullptr};
        if (posix_spawnp(&child, program, nullptr, nullptr, args, environ) != 0 ||
            waitpid(child, nullptr, 0) != child) {
            return 1;
        }
        write_file("spawn_parent", "A");
        return read_file("spawn_parent") == "A" ? 0 : 2;
    });
    EXPECT_EQ(status, 0);
    EXPECT_EQ(unlink("spawn_parent"), 0);
}
