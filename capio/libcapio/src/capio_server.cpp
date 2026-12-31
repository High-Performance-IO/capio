/**
 * @file capio_server.cpp
 * @brief Implementation of `CapioServer` for optional `capio_server` startup, readiness waiting,
 * and multi-process workflow teardown in `libcapio` / `libcapio_fs`.
 */

#include "libcapio.hpp"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/constants.hpp"
#include "common/platform.hpp"

/**
 * @brief RAII guard serializing `capio_server` bootstrap across processes of the same workflow.
 */
class CapioServer::StartupLock {
  private:
    int _fd = -1;      ///< Shared-memory descriptor backing the exclusive startup lock.
    std::string _name; ///< Shared-memory lock object name (`<workflow>.lock`).

  public:
    /**
     * @brief Attempt to acquire the exclusive startup lock for @p workflow.
     * @param workflow Logical workflow name.
     */
    explicit StartupLock(const std::string &workflow) : _name(workflow + ".lock") {
        _fd = shm_open(_name.c_str(), O_CREAT | O_EXCL | O_RDWR, S_IRUSR | S_IWUSR);
    }

    /**
     * @brief Release and unlink the startup lock if held.
     */
    ~StartupLock() {
        if (_fd != -1) {
            ::close(_fd);
            shm_unlink(_name.c_str());
        }
    }

    StartupLock(const StartupLock &)            = delete;
    StartupLock &operator=(const StartupLock &) = delete;

    /**
     * @brief Report whether this process acquired the bootstrap lock.
     * @return `true` if this process owns the right to start `capio_server`.
     */
    explicit operator bool() const { return _fd != -1; }
};

/**
 * @brief Per-workflow flock tracker ensuring a spawned server stops only after the last client.
 */
class CapioServer::WorkflowClients {
  private:
    /// @brief Result of attempting to open and flock the coordination file.
    enum class Outcome {
        locked,  ///< Lock acquired on the current coordination file inode.
        removed, ///< File was unlinked while waiting for the lock; caller should retry.
        failed   ///< Open or flock failed with an error.
    };

    std::string _file; ///< Path to the per-workflow flock file.
    int _fd = -1;      ///< Held lock descriptor, or `-1` when not joined.

    /**
     * @brief Open `_file` and acquire `flock` @p operation, verifying the inode was not unlinked.
     * @param flags Additional `open(2)` flags (e.g. `O_CREAT`).
     * @param operation `flock(2)` operation (`LOCK_SH` or `LOCK_EX | LOCK_NB`).
     * @return Lock acquisition outcome.
     */
    Outcome lock(const int flags, const int operation) {
        _fd = ::open(_file.c_str(), flags | O_RDWR | O_CLOEXEC, S_IRUSR | S_IWUSR);
        if (_fd == -1) {
            return Outcome::failed;
        }
        int result = 0;
        do {
            result = ::flock(_fd, operation);
        } while (result == -1 && errno == EINTR);
        struct stat locked{};
        struct stat current{};
        if (result == 0 && ::fstat(_fd, &locked) == 0 && ::stat(_file.c_str(), &current) == 0 &&
            locked.st_ino == current.st_ino) {
            return Outcome::locked;
        }
        unlock();
        return result == 0 ? Outcome::removed : Outcome::failed;
    }

    /**
     * @brief Close the currently held lock file descriptor, releasing its `flock`.
     */
    void unlock() {
        if (_fd != -1) {
            ::close(_fd);
            _fd = -1;
        }
    }

    /**
     * @brief Poll @p condition until it returns `true` or @p timeout elapses.
     * @tparam Condition Callable returning `bool`.
     * @param timeout Maximum wait duration.
     * @param condition Predicate to poll.
     * @return `true` if @p condition became true before @p timeout.
     */
    template <typename Condition>
    static bool waitUntil(const std::chrono::milliseconds timeout, Condition &&condition) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!condition()) {
            if (std::chrono::steady_clock::now() >= deadline) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return true;
    }

    /**
     * @brief Send `SIGTERM` to @p pid if it still matches @p started and wait for exit.
     * @param pid Target server process ID.
     * @param started Process start-time token recorded when @p pid was spawned.
     * @return `true` if the server process has exited.
     */
    static bool stopProcess(const pid_t pid, const std::string &started) {
        if (started.empty() || Platform::processStartTime(pid) != started) {
            return true;
        }
        ::kill(pid, SIGTERM);
        return waitUntil(std::chrono::seconds(20),
                         [&] { return Platform::processStartTime(pid) != started; });
    }

  public:
    /**
     * @brief Join the shared workflow lock for @p workflow.
     * @param workflow Logical workflow name.
     */
    void join(const std::string &workflow) {
        unlock();
        _file = Platform::shmDir() + "/" + workflow + "_libcapio_clients";
        while (lock(O_CREAT, LOCK_SH) == Outcome::removed) {
        }
    }

    /**
     * @brief Re-acquire an independent open file description lock in a forked child.
     */
    void rejoin() {
        if (_fd != -1) {
            const int inherited = std::exchange(_fd, -1);
            while (lock(O_CREAT, LOCK_SH) == Outcome::removed) {
            }
            ::close(inherited);
        }
    }

    /**
     * @brief Leave the workflow lock and stop @p server if this was the last joined process.
     * @param server PID of the server to stop once no clients remain, or `-1` to leave unchanged.
     */
    void leave(const pid_t server) {
        if (_fd == -1) {
            if (server > 0) {
                stopProcess(server, Platform::processStartTime(server));
            }
            return;
        }
        if (server > 0) {
            const std::string record =
                std::to_string(server) + " " + Platform::processStartTime(server);
            if (::ftruncate(_fd, 0) != 0 || ::pwrite(_fd, record.data(), record.size(), 0) !=
                                                static_cast<ssize_t>(record.size())) {
                stopProcess(server, Platform::processStartTime(server));
            }
        }
        unlock();
        if (lock(0, LOCK_EX | LOCK_NB) != Outcome::locked) {
            return;
        }
        std::ifstream record(_file);
        pid_t pid = -1;
        std::string started;
        if (!(record >> pid >> started) || stopProcess(pid, started)) {
            ::unlink(_file.c_str());
        }
        unlock();
    }
};

/**
 * @brief Process-shared internal state and launch helpers of `CapioServer`.
 */
class CapioServer::State {
  public:
    /// @brief Cached CAPIO process identity (`CAPIO_DIR`, `CAPIO_APP_NAME`, `CAPIO_WORKFLOW_NAME`).
    struct Identity {
        std::string dir;      ///< Requested or effective `CAPIO_DIR`.
        std::string app;      ///< Requested or effective `CAPIO_APP_NAME`.
        std::string workflow; ///< Requested or effective `CAPIO_WORKFLOW_NAME`.

        /**
         * @brief Compare two identities for equality.
         * @param other Identity to compare against.
         * @return `true` if directory, application, and workflow names all match.
         */
        bool operator==(const Identity &other) const {
            return dir == other.dir && app == other.app && workflow == other.workflow;
        }
    };

    /// @brief Serializes `CapioServer::start()` / `stop()`; replaced in `onForkChild()`.
    static inline std::unique_ptr<std::mutex> server_mutex = std::make_unique<std::mutex>();

    /// @brief PID of the `capio_server` spawned by this process, or `-1` if none.
    static inline pid_t server_pid = -1;

    /// @brief Workflow name currently joined by this process.
    static inline std::string active_workflow;

    /// @brief Options identity from the first successful `start()` in this process.
    static inline std::optional<Identity> given_identity;

    /// @brief Effective environment identity from the first successful `start()` in this process.
    static inline std::optional<Identity> effective_identity;

    /// @brief Per-workflow client flock tracker for this process.
    static inline WorkflowClients clients;

    /**
     * @brief Return environment variable @p name, initializing it to @p fallback if unset.
     * @param name Environment variable name.
     * @param fallback Value to set when @p name is currently unset.
     * @return Effective value of @p name.
     */
    static std::string ensureEnv(const char *name, const std::string &fallback) {
        ::setenv(name, fallback.c_str(), 0);
        const char *value = std::getenv(name);
        return value != nullptr ? std::string(value) : fallback;
    }

    /**
     * @brief Check whether shared-memory object @p name exists.
     * @param name POSIX shared-memory object name.
     * @return `true` if `shm_open(O_RDONLY)` succeeds.
     */
    static bool shmExists(const std::string &name) {
        const int fd = shm_open(name.c_str(), O_RDONLY, 0);
        if (fd == -1) {
            return false;
        }
        ::close(fd);
        return true;
    }

    /**
     * @brief Check whether shared-memory object @p name exists and has a non-zero size.
     * @param name POSIX shared-memory object name.
     * @return `true` if @p name can be opened and `st_size > 0`.
     */
    static bool shmReady(const std::string &name) {
        const int fd = shm_open(name.c_str(), O_RDONLY, 0);
        if (fd == -1) {
            return false;
        }
        struct stat info{};
        const bool ready = ::fstat(fd, &info) == 0 && info.st_size > 0;
        ::close(fd);
        return ready;
    }

    /**
     * @brief Poll @p condition until it returns `true` or @p timeout elapses.
     * @tparam Condition Callable returning `bool`.
     * @param timeout Maximum wait duration.
     * @param condition Predicate to poll.
     * @return `true` if @p condition became true before @p timeout.
     */
    template <typename Condition>
    static bool waitUntil(const std::chrono::milliseconds timeout, Condition &&condition) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!condition()) {
            if (std::chrono::steady_clock::now() >= deadline) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return true;
    }

    /**
     * @brief Check (non-blocking) whether the server spawned by this process has exited.
     * @return `true` if a spawned server exited and was reaped.
     */
    static bool serverExited() {
        if (server_pid <= 0) {
            return false;
        }
        const pid_t res = ::waitpid(server_pid, nullptr, WNOHANG);
        return res == server_pid || (res < 0 && errno == ECHILD);
    }

    /**
     * @brief Locate an executable by absolute/relative path or via `PATH`.
     * @param name Executable path or bare command name.
     * @return Resolved executable path.
     * @throws std::runtime_error If no executable file matching @p name is found.
     */
    static std::string findExecutable(const std::string &name) {
        if (name.find('/') == std::string::npos) {
            const char *path = std::getenv("PATH");
            std::stringstream directories(path != nullptr ? path : "");
            for (std::string directory; std::getline(directories, directory, ':');) {
                const auto candidate = std::filesystem::path(directory) / name;
                if (::access(candidate.c_str(), X_OK) == 0) {
                    return candidate.string();
                }
            }
        } else if (::access(name.c_str(), X_OK) == 0) {
            return name;
        }
        throw std::runtime_error("Could not locate the capio_server executable: " + name);
    }

    /**
     * @brief Report whether @p overrides already specifies a `capio.root=` assignment.
     * @param overrides Extra `-o KEY=VALUE` overrides.
     * @return `true` if any override sets `capio.root`.
     */
    static bool hasRootOverride(const std::vector<std::string> &overrides) {
        for (const auto &entry : overrides) {
            if (entry.rfind("capio.root=", 0) == 0) {
                return true;
            }
        }
        return false;
    }

    /**
     * @brief Spawn `capio_server` with the requested options using `posix_spawn`.
     * @param options Startup options.
     * @param capio_dir Resolved `CAPIO_DIR` directory.
     * @return Spawned server PID.
     * @throws std::runtime_error If the executable cannot be found or spawned.
     */
    static pid_t spawnServer(const Options &options, const std::string &capio_dir) {
        std::vector<std::string> arguments{findExecutable(options.executable)};
        if (!options.server_config_path.empty()) {
            arguments.push_back(options.server_config_path);
        } else {
            arguments.push_back("-o");
            arguments.push_back("capio.backend.selected=none");
        }
        if (!options.config_path.empty()) {
            arguments.push_back("-o");
            arguments.push_back("capiocl.config_path=" + options.config_path);
        }
        if (!CapioClient::isMemoryVariant() && options.server_config_path.empty() &&
            !hasRootOverride(options.overrides)) {
            arguments.push_back("-o");
            arguments.push_back("capio.root=" + capio_dir);
        }
        for (const auto &override_arg : options.overrides) {
            arguments.push_back("-o");
            arguments.push_back(override_arg);
        }

        std::vector<char *> argv;
        argv.reserve(arguments.size() + 1);
        for (auto &argument : arguments) {
            argv.push_back(argument.data());
        }
        argv.push_back(nullptr);

        pid_t pid = -1;
        if (const int error = ::posix_spawn(&pid, argv[0], nullptr, nullptr, argv.data(),
                                            Platform::processEnviron());
            error != 0) {
            throw std::runtime_error("Could not start " + arguments[0] + ": " +
                                     std::strerror(error));
        }
        return pid;
    }
};

pid_t CapioServer::start() { return start(Options{}); }

pid_t CapioServer::start(const Options &options) {
    const std::lock_guard lock(*State::server_mutex);
    if (CapioClient::isConnected()) {
        return State::server_pid;
    }

    const std::string fallback_dir = std::filesystem::absolute(options.capio_dir).string();
    const std::string fallback_app =
        options.app_name.empty() ? std::string(CAPIO_DEFAULT_APP_NAME) : options.app_name;
    const std::string fallback_workflow = options.workflow_name.empty()
                                              ? std::string(CAPIO_DEFAULT_WORKFLOW_NAME)
                                              : options.workflow_name;

    const State::Identity given{fallback_dir, fallback_app, fallback_workflow};
    if (State::given_identity && !(*State::given_identity == given)) {
        throw std::runtime_error("CAPIO was already initialized in this process with CAPIO_DIR=" +
                                 State::effective_identity->dir +
                                 ", CAPIO_APP_NAME=" + State::effective_identity->app +
                                 ", CAPIO_WORKFLOW_NAME=" + State::effective_identity->workflow +
                                 ": use another process to switch workflows");
    }

    const std::string capio_dir = State::ensureEnv("CAPIO_DIR", fallback_dir);
    const std::string app_name  = State::ensureEnv("CAPIO_APP_NAME", fallback_app);
    const std::string workflow  = State::ensureEnv("CAPIO_WORKFLOW_NAME", fallback_workflow);

    if (!CapioClient::isMemoryVariant() && !std::filesystem::is_directory(capio_dir)) {
        throw std::runtime_error("CAPIO_DIR=" + capio_dir +
                                 " is not a directory: the fs variant keeps its files there");
    }

    State::clients.join(workflow);
    try {
        {
            const StartupLock boot_lock(workflow);
            if (boot_lock && !State::shmExists(workflow)) {
                State::server_pid = State::spawnServer(options, capio_dir);
            }
            const std::string requests = workflow + "_" + SHM_COMM_CHAN_NAME;
            bool exited                = false;
            const int timeout_s        = options.timeout_seconds > 0 ? options.timeout_seconds : 1;
            const bool ready           = State::waitUntil(std::chrono::seconds(timeout_s), [&] {
                exited = State::serverExited();
                return exited || (State::shmExists(workflow) && State::shmReady(requests));
            });
            if (exited) {
                State::server_pid = -1;
                throw std::runtime_error("The CAPIO server exited while starting");
            }
            if (!ready) {
                if (State::server_pid > 0) {
                    ::kill(State::server_pid, SIGTERM);
                    ::waitpid(State::server_pid, nullptr, 0);
                    State::server_pid = -1;
                }
                throw std::runtime_error("The CAPIO server of workflow " + workflow +
                                         " is not ready after " + std::to_string(timeout_s) +
                                         " seconds");
            }
        }
        CapioClient::connect();
    } catch (...) {
        State::clients.leave(State::server_pid);
        State::serverExited();
        State::server_pid = -1;
        throw;
    }

    State::given_identity     = given;
    State::effective_identity = State::Identity{capio_dir, app_name, workflow};
    State::active_workflow    = workflow;
    return State::server_pid;
}

void CapioServer::stop(const bool stop_server) {
    const std::lock_guard lock(*State::server_mutex);
    if (CapioClient::isConnected()) {
        const long tid = CapioClient::disconnect();
        if (tid >= 0 && !State::active_workflow.empty()) {
            const std::string responses =
                State::active_workflow + "_" + SHM_COMM_CHAN_NAME_RESP + std::to_string(tid);
            State::waitUntil(std::chrono::seconds(5),
                             [&] { return !State::shmExists(responses) || State::serverExited(); });
        }
    }
    if (stop_server && State::server_pid > 0) {
        State::clients.leave(State::server_pid);
        State::serverExited();
        State::server_pid = -1;
    } else {
        State::clients.leave(-1);
    }
    State::active_workflow.clear();
}

pid_t CapioServer::serverPid() {
    const std::lock_guard lock(*State::server_mutex);
    return State::server_pid;
}

void CapioServer::onForkChild() {
    static_cast<void>(State::server_mutex.release());
    State::server_mutex = std::make_unique<std::mutex>();
    State::server_pid   = -1;
    State::clients.rejoin();
}
