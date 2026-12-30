/**
 * @file signals.hpp
 * @brief Server signal installation and single-winner graceful shutdown handler.
 */
#ifndef CAPIO_SERVER_HANDLERS_SIGNALS_HPP
#define CAPIO_SERVER_HANDLERS_SIGNALS_HPP

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>

#include <unistd.h>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "client-manager/request.hpp"
#include "control/service.hpp"
#include "remote/backend.hpp"
#include "remote/discovery.hpp"
#include "remote/listener.hpp"
#include "utils/common.hpp"
#include "utils/thread_manager.hpp"

#ifdef CAPIO_COVERAGE
extern "C" void __gcov_dump(void);
#endif

/// @brief Thread identifier currently running server teardown, or `0` before shutdown starts.
inline std::atomic<pid_t> shutdown_thread{0};

/**
 * @brief Signal handler performing coordinated, single-winner CAPIO server shutdown.
 *
 * Uses an atomic compare-exchange on `shutdown_thread` so global teardown runs exactly once even
 * when multiple termination signals arrive or a worker faults during shutdown:
 * - A re-entrant fault on the teardown thread itself exits immediately with `_exit(EXIT_FAILURE)`.
 * - Duplicate termination signals (`SIGTERM`, `SIGINT`, `SIGQUIT`) on other threads simply return.
 * - Faults on other threads during teardown park via `pause()` until `exit()` terminates the
 *   process.
 *
 * The winning thread stops subsystems in dependency order: ControlService, ClientRequestManager,
 * ThreadManager (cancelling waiters and waiting for tasks), DiscoveryService, and RemoteListener,
 * then deletes the global managers and backend (or flushes coverage via `__gcov_dump()` and exits
 * immediately when `CAPIO_COVERAGE` is defined).
 *
 * @param signum Signal number received.
 * @param info Extended signal metadata (`siginfo_t`), or `nullptr`.
 * @param ptr Opaque `ucontext_t` pointer supplied by the kernel (unused).
 */
inline void sig_term_handler(int signum, siginfo_t *info, void *ptr) {
    // The teardown below frees the global managers, so it must run exactly once. Signals are
    // delivered to any thread that does not block them: a second SIGTERM (e.g. a launcher and a
    // cleanup script both terminating the server), or a fault in a worker thread using a manager
    // that is being freed, would otherwise run a second, concurrent teardown (double free).
    if (pid_t expected = 0; !shutdown_thread.compare_exchange_strong(expected, gettid())) {
        if (expected == gettid()) {
            // the teardown itself raised a fault: running it again cannot succeed
            _exit(EXIT_FAILURE);
        }
        if (signum == SIGTERM || signum == SIGINT || signum == SIGQUIT) {
            return; // shutdown already in progress on another thread
        }
        // a fault on another thread while shutting down: park it until exit() ends the process
        for (;;) {
            pause();
        }
    }

    START_LOG(gettid(), "call(signal=[%d] (%s) from process with pid=%ld)", signum,
              strsignal(signum), info != nullptr ? info->si_pid : -1);
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "shutting down server");

    if (signum == SIGSEGV) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Segfault detected!");
    }

    // No monitor reads the managers while they are freed
    if (control_service != nullptr) {
        control_service->stop();
    }

    // The request being handled finishes first: it uses the managers freed below, and it may
    // start a thread
    if (!ClientRequestManager::stop(std::chrono::seconds(5))) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "a request is still being handled");
    }
    // No thread starts any more, and the tasks (the closes being counted) finish: the waiters are
    // only logged, as what they wait for may never come
    if (!thread_manager().stop(std::chrono::seconds(10))) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "some tasks did not finish");
    }

#ifdef CAPIO_COVERAGE
    // skip unsafe global teardown in coverage runs until backend shutdown is synchronized.
    __gcov_dump();
    std::_Exit(EXIT_SUCCESS);
#endif

    // free all the memory used
    discovery_service->stop();
    // The handlers of the other servers' requests use the managers that are freed below
    RemoteListener::stop(std::chrono::seconds(2));
    delete client_manager;
    delete storage_manager;
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "data_buffers cleanup completed");

    delete backend;

    delete discovery_service;

    CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "shutdown completed");

    exit(EXIT_SUCCESS);
}

/**
 * @brief Install sig_term_handler() for termination/fault signals and ignore `SIGPIPE`.
 *
 * Registers sig_term_handler() with `SA_SIGINFO` for `SIGTERM`, `SIGILL`, `SIGABRT`, `SIGFPE`,
 * `SIGSEGV`, `SIGQUIT`, and `SIGINT`, and sets `SIGPIPE` to `SIG_IGN` so writes to a peer server
 * connection that closed unexpectedly fail with `EPIPE` instead of terminating the server. Exits
 * via `ERR_EXIT` if signal installation fails.
 */
inline void setup_signal_handlers() {
    START_LOG(gettid(), "call()");
    static struct sigaction sigact;
    memset(&sigact, 0, sizeof(sigact));
    sigact.sa_sigaction = sig_term_handler;
    sigact.sa_flags     = SA_SIGINFO;
    int res             = sigaction(SIGTERM, &sigact, nullptr);
    res                 = res | sigaction(SIGILL, &sigact, nullptr);
    res                 = res | sigaction(SIGABRT, &sigact, nullptr);
    res                 = res | sigaction(SIGFPE, &sigact, nullptr);
    res                 = res | sigaction(SIGSEGV, &sigact, nullptr);
    res                 = res | sigaction(SIGQUIT, &sigact, nullptr);
    res                 = res | sigaction(SIGINT, &sigact, nullptr);
    // A write to a connection that another server has closed must fail with EPIPE, and not end this
    // server
    static struct sigaction ignore;
    memset(&ignore, 0, sizeof(ignore));
    ignore.sa_handler = SIG_IGN;
    res               = res | sigaction(SIGPIPE, &ignore, nullptr);
    if (res == -1) {
        ERR_EXIT("sigaction for SIGTERM");
    }

    CALF_PRINT_COLOR(CALF_CLI_LEVEL_STATUS, "Installed signal handlers");
}

#endif // CAPIO_SERVER_HANDLERS_SIGNALS_HPP
