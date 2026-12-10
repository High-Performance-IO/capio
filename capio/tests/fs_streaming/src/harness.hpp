#ifndef CAPIO_TESTS_FS_STREAMING_HARNESS_HPP
#define CAPIO_TESTS_FS_STREAMING_HARNESS_HPP

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <gtest/gtest.h>
#include <sys/wait.h>
#include <unistd.h>

/**
 * The code of an application of a test: a lambda that captures nothing. It runs in a process of its
 * own, preloaded with CAPIO and started in CAPIO_DIR, where its failed assertions make the
 * application fail.
 */
using AppBody = void (*)();

/// @brief The first argument of the test program when it runs an AppBody instead of the tests
constexpr char APP_FLAG[] = "--capio-app";

/// @brief An application is the test program started again: an AppBody is found there by its
/// distance from this function, which does not depend on where the program is loaded
inline void app_anchor() {}

inline std::intptr_t app_offset(const AppBody body) {
    return reinterpret_cast<std::intptr_t>(body) - reinterpret_cast<std::intptr_t>(&app_anchor);
}

inline AppBody app_at(const std::intptr_t offset) {
    return reinterpret_cast<AppBody>(reinterpret_cast<std::intptr_t>(&app_anchor) + offset);
}

/* ------------------------------------------------------------------ used by the applications */

inline testing::AssertionResult failedCall(const char *call, const std::string &path) {
    const int error = errno;
    return testing::AssertionFailure() << call << " of " << path << ": " << strerror(error);
}

/// @brief Open @p path with @p flags, write @p content and close it
inline testing::AssertionResult writeFile(const std::string &path, const std::string &content,
                                          const int flags = O_CREAT | O_WRONLY | O_TRUNC) {
    const int fd = open(path.c_str(), flags, 0644);
    if (fd < 0) {
        return failedCall("open", path);
    }
    if (write(fd, content.data(), content.size()) != static_cast<ssize_t>(content.size())) {
        return failedCall("write", path);
    }
    if (close(fd) != 0) {
        return failedCall("close", path);
    }
    return testing::AssertionSuccess();
}

/// @brief What read returns on @p fd up to the end of the file
inline std::string readToEnd(const int fd) {
    std::string content;
    char buffer[4096];
    ssize_t count;
    while ((count = read(fd, buffer, sizeof(buffer))) > 0) {
        content.append(buffer, count);
    }
    EXPECT_EQ(count, 0) << "read: " << strerror(errno);
    return content;
}

/// @brief The content of @p path, opened, read to its end and closed
inline std::string readFile(const std::string &path) {
    const int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        ADD_FAILURE() << "open of " << path << ": " << strerror(errno);
        return {};
    }
    auto content = readToEnd(fd);
    EXPECT_EQ(close(fd), 0) << path << ": " << strerror(errno);
    return content;
}

using Names = std::set<std::string>;

/// @brief The names that readdir returns on @p dir from its position, without the hidden ones
inline Names readEntries(DIR *dir) {
    Names names;
    errno = 0;
    while (const auto *entry = readdir(dir)) {
        if (entry->d_name[0] != '.') {
            names.insert(entry->d_name);
        }
    }
    EXPECT_EQ(errno, 0) << "readdir: " << strerror(errno);
    return names;
}

/// @brief The entries of the directory @p path, without the hidden ones
inline Names listDirectory(const std::string &path) {
    DIR *dir = opendir(path.c_str());
    if (dir == nullptr) {
        ADD_FAILURE() << "opendir of " << path << ": " << strerror(errno);
        return {};
    }
    auto names = readEntries(dir);
    EXPECT_EQ(closedir(dir), 0) << path << ": " << strerror(errno);
    return names;
}

/* ------------------------------------------------------------------------- used by the tests */

/// @brief A file or directory of the CAPIO-CL configuration of a test
struct Stream {
    std::string name;
    std::string rule = "on_close";
    std::string mode = "update";
    long n_files     = -1;
    bool produced    = true; ///< Whether app "prod" produces it. App "cons" always consumes it.
};

inline std::string setting(const char *name, const char *otherwise) {
    const char *value = std::getenv(name);
    return value != nullptr ? value : otherwise;
}

inline std::string fsLibrary() { return setting("CAPIO_FS_LIBRARY", "libcapio_posix_fs.so"); }

inline std::string memoryLibrary() { return setting("CAPIO_MEMORY_LIBRARY", "libcapio_posix.so"); }

inline std::string slurp(const std::filesystem::path &path) {
    std::ostringstream content;
    content << std::ifstream(path).rdbuf();
    return content.str();
}

struct App {
    pid_t pid;
    std::filesystem::path output;
};

struct AppResult {
    bool finished;
    int status; ///< As waitpid returns it
    std::string output;
};

/// @brief Whether the application ran to its end and none of its assertions failed
inline testing::AssertionResult succeeded(const AppResult &result) {
    if (!result.finished) {
        return testing::AssertionFailure() << "the app is still waiting. Its output:\n"
                                           << result.output;
    }
    if (!WIFEXITED(result.status) || WEXITSTATUS(result.status) != 0) {
        return testing::AssertionFailure() << "the app failed:\n" << result.output;
    }
    return testing::AssertionSuccess();
}

/// @brief Whether the server turned the application away, with @p reason, before it ran
inline testing::AssertionResult refused(const AppResult &result, const std::string &reason) {
    if (!result.finished || !WIFEXITED(result.status) || WEXITSTATUS(result.status) == 0 ||
        result.output.find(reason) == std::string::npos ||
        result.output.find("not refused") != std::string::npos) {
        return testing::AssertionFailure()
               << "the app was not refused with \"" << reason << "\". Its output:\n"
               << result.output;
    }
    return testing::AssertionSuccess();
}

/// @brief The body of an application that the server must refuse
inline void notRefused() { ADD_FAILURE() << "not refused"; }

/**
 * What the tests share: a new CAPIO_DIR, a server and the applications started in it. At the end of
 * its scope they are stopped and removed.
 */
class CapioWorkflow {
    std::string name;
    pid_t server = -1;
    int n_apps   = 0;
    std::vector<pid_t> running;

    static bool reap(const pid_t pid, const std::chrono::milliseconds timeout, int *status) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (waitpid(pid, status, WNOHANG) == 0) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return true;
    }

    /// @param env "NAME=value" to set a variable, "NAME" to unset it
    static pid_t spawn(const std::vector<std::string> &command, const std::vector<std::string> &env,
                       const std::filesystem::path &output, const std::filesystem::path &cwd) {
        const pid_t pid = fork();
        if (pid == 0) {
            for (const auto &entry : env) {
                const auto equals = entry.find('=');
                if (equals == std::string::npos) {
                    unsetenv(entry.c_str());
                    continue;
                }
                setenv(entry.substr(0, equals).c_str(), entry.substr(equals + 1).c_str(), 1);
            }
            unsetenv("OLDPWD");
            const int out = open(output.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0644);
            dup2(out, STDOUT_FILENO);
            dup2(out, STDERR_FILENO);
            close(out);
            if (chdir(cwd.c_str()) != 0) {
                _exit(126);
            }
            std::vector<char *> args;
            for (const auto &argument : command) {
                args.push_back(const_cast<char *>(argument.c_str()));
            }
            args.push_back(nullptr);
            execvp(args[0], args.data());
            _exit(127);
        }
        return pid;
    }

    App launch(const AppBody body, const std::vector<std::string> &env,
               const std::filesystem::path &cwd) {
        const auto program = std::filesystem::read_symlink("/proc/self/exe").string();
        App app{0, root / ("app" + std::to_string(n_apps++))};
        app.pid =
            spawn({program, APP_FLAG, std::to_string(app_offset(body))}, env, app.output, cwd);
        running.push_back(app.pid);
        return app;
    }

  public:
    std::filesystem::path root; ///< Outside CAPIO_DIR
    std::filesystem::path work; ///< The CAPIO_DIR

    /// @brief A workflow with no server yet: see startServer
    CapioWorkflow() {
        auto pattern = (std::filesystem::temp_directory_path() / "capio_fs_XXXXXX").string();
        if (mkdtemp(pattern.data()) == nullptr) {
            throw std::runtime_error("mkdtemp failed");
        }
        root = std::filesystem::canonical(pattern);
        work = root / "work";
        name = root.filename().string();
        std::filesystem::create_directory(work);
    }

    CapioWorkflow(const CapioWorkflow &)            = delete;
    CapioWorkflow &operator=(const CapioWorkflow &) = delete;

    ~CapioWorkflow() {
        for (const auto pid : running) {
            kill(pid, SIGKILL);
            waitpid(pid, nullptr, 0);
        }
        stopServer();
        if (testing::Test::HasFailure()) {
            std::cout << "server log:\n" << slurp(root / "server.log") << std::endl;
        }
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }

    void stopServer() {
        if (server > 0) {
            kill(server, SIGTERM);
            if (!reap(server, std::chrono::seconds(5), nullptr)) {
                kill(server, SIGKILL);
                waitpid(server, nullptr, 0);
            }
            server = -1;
        }
        // What killed clients left in shared memory, and a server built for coverage, which skips
        // its teardown: the canary among it would stop the next server of the workflow
        std::error_code error;
        for (const auto &entry : std::filesystem::directory_iterator("/dev/shm", error)) {
            if (entry.path().filename().string().find(name) != std::string::npos) {
                std::filesystem::remove(entry.path(), error);
            }
        }
    }

    /// @brief Start the server with @p streams, or without a configuration file if there are none,
    /// streaming through work (capio.root) unless @p with_root is false: then the first app's
    /// CAPIO_DIR is used
    void startServer(const std::vector<Stream> &streams, const bool with_root = true) {
        std::vector<std::string> command{setting("CAPIO_SERVER_PATH", "capio_server")};
        if (!streams.empty()) {
            std::string outputs, inputs, rules;
            for (const auto &stream : streams) {
                // Virtual: "/" is the apps' CAPIO_DIR, work
                const auto path = "\"" + (std::filesystem::path("/") / stream.name).string() + "\"";
                const auto comma = inputs.empty() ? "" : ",";
                inputs += comma + path;
                if (stream.produced) {
                    outputs += (outputs.empty() ? "" : ",") + path;
                }
                rules += comma;
                rules += stream.rule == "on_n_files" ? R"({"dirname":[)" : R"({"name":[)";
                rules += path + R"(],"committed":")" + stream.rule + R"(","mode":")" + stream.mode +
                         "\"";
                if (stream.n_files >= 0) {
                    rules += R"(,"n_files":)" + std::to_string(stream.n_files);
                }
                rules += "}";
            }
            std::ofstream(root / "config.json")
                << R"({"name":")" << name << R"(","IO_Graph":[{"name":"prod","input_stream":[],)"
                << R"("output_stream":[)" << outputs << R"(],"streaming":[)" << rules
                << R"(]},{"name":"cons","input_stream":[)" << inputs
                << R"(],"output_stream":[],"streaming":[)" << rules << "]}]}";
            command.emplace_back("-o");
            command.push_back("capiocl.config_path=" + (root / "config.json").string());
        }
        if (with_root) {
            command.emplace_back("-o");
            command.push_back("capio.root=" + work.string());
        }
        server = spawn(command, {"CAPIO_DIR", "CAPIO_WORKFLOW_NAME=" + name, "LD_PRELOAD="},
                       root / "server.log", root);
        for (int i = 0; i < 1000; ++i) {
            if (slurp(root / "server.log").find("successfully started") != std::string::npos) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        throw std::runtime_error("the server did not start:\n" + slurp(root / "server.log"));
    }

    /// @brief Start the application @p app_name, or one with no CAPIO_APP_NAME if it is empty,
    /// preloading @p library, in @p capio_dir, which is created if needed
    App start(const std::string &app_name, const AppBody body, const std::string &library,
              const std::filesystem::path &capio_dir) {
        std::filesystem::create_directories(capio_dir);
        std::vector<std::string> env{"CAPIO_DIR=" + capio_dir.string(),
                                     "CAPIO_WORKFLOW_NAME=" + name, "LD_PRELOAD=" + library};
        if (!app_name.empty()) {
            env.push_back("CAPIO_APP_NAME=" + app_name);
        }
        return launch(body, env, capio_dir);
    }

    /// @brief Start the application @p app_name in work, preloading @p library
    App start(const std::string &app_name, const AppBody body,
              const std::string &library = fsLibrary()) {
        return start(app_name, body, library, work);
    }

    /// @brief Start an application in work without CAPIO_DIR, preloading @p library
    App startWithoutCapioDir(const AppBody body, const std::string &library) {
        return launch(body, {"CAPIO_DIR", "LD_PRELOAD=" + library}, work);
    }

    /// @brief Wait for @p app to end, for at most a generous time in case it hangs
    AppResult finish(const App &app) {
        int status          = 0;
        const bool finished = reap(app.pid, std::chrono::seconds(30), &status);
        if (finished) {
            running.erase(std::find(running.begin(), running.end(), app.pid));
        }
        return {finished, status, slurp(app.output)};
    }

    /// @brief Run the application @p app_name to its end, with the FS variant
    testing::AssertionResult run(const std::string &app_name, const AppBody body) {
        return succeeded(finish(start(app_name, body)));
    }
};

/// @brief EXPECT_TRUE for what CapioWorkflow::run, succeeded and refused return: it reports their
/// message at the line of the test, without printing the whole code of the application
#define EXPECT_APP(...)                                                                            \
    if (const testing::AssertionResult app_result_ = __VA_ARGS__) {                                \
    } else                                                                                         \
        ADD_FAILURE() << app_result_.message()

#endif // CAPIO_TESTS_FS_STREAMING_HARNESS_HPP
