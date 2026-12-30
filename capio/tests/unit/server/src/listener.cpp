#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <typeinfo>

#include "child.hpp"
#include "remote/listener.hpp"
#include "storage/buffer/buffer.hpp"
#include "test_backend.hpp"
#include "utils/signals.hpp"

namespace {

/// @brief Sets the configuration of the server to the one of the @p overrides (key=value)
void configure(const std::vector<std::string> &overrides) {
    RuntimeConfiguration::set(RuntimeConfiguration(std::nullopt, overrides));
}

/// @brief Hands out the requests of @ref script, then throws to end the listener's loop
class ScriptedBackend : public RecordingBackend {
  public:
    std::deque<std::string> script;
    RemoteRequest read_next_request() override {
        if (script.empty()) {
            throw std::runtime_error("end of the script");
        }
        std::string next = script.front();
        script.pop_front();
        return {next, std::string("peer")};
    }
};

} // namespace

/*
 * Each in a child: select_backend reads the global configuration, and an MPI or MTCL backend can be
 * made once in a process.
 */
TEST(SelectBackendTest, TheConfigurationNamesTheBackend) {
    for (const auto &[name, type] : std::vector<std::pair<std::string, std::string>>{
             {"", typeid(NoneBackend).name()},
             {"none", typeid(NoneBackend).name()},
             {"no-such-backend", typeid(NoneBackend).name()},
             {"mtcl", typeid(MTCLBackend).name()},
#ifdef CAPIO_HAS_MPI
             {"mpi", typeid(MPIBackend).name()},
             {"mpisync", typeid(MPISYNCBackend).name()},
#endif
         }) {
        EXPECT_EQ(run_in_child([&name, &type] {
                      std::vector<std::string> arguments;
                      if (!name.empty()) {
                          arguments.push_back("capio.backend.selected=" + std::string(name));
                      }
                      if (name == "mtcl") { // a port no other test uses
                          arguments.insert(arguments.end(),
                                           {"capio.backend.config.mtcl.port=7699",
                                            "capio.backend.config.mtcl.poll_interval_us=1000"});
                      }
                      configure(arguments);
                      std::array<char *, 2> argv{const_cast<char *>("capio_server"), nullptr};
                      select_backend(1, argv.data());
                      EXPECT_EQ(typeid(*backend).name(), type);
                      delete backend;
                      backend = nullptr;
                  }),
                  0)
            << name;
    }
}

TEST(RemoteListenerTest, ANoneBackendHasNoListener) {
    NoneBackend none(0, nullptr);
    ScopedTestBackend scoped(&none);
    RemoteListener::run(); // returns at once: no other server can send anything
}

TEST(RemoteListenerTest, RequestsGoToTheirHandlersAndInvalidOnesAreIgnored) {
    ScriptedBackend scripted;
    ScopedTestBackend scoped(&scripted);
    scripted.script = {"9999 a code past the last one", "abcd not a code",
                       "0006 /listener/announced"};
    EXPECT_THROW(RemoteListener::run(), std::runtime_error);
    // The announce made the sender the home of the file
    EXPECT_EQ(home_node_service->getHome("/listener/announced"),
              std::optional<std::string>("peer"));
    home_node_service->forget("/listener/announced", "peer");
}

/*
 * As the server does when it terminates. In a child: the listener is stopped for good.
 */
TEST(RemoteListenerTest, TheListenerEndsWhenTheServerStops) {
    EXPECT_EQ(run_in_child([] {
                  /// No request arrives until it is interrupted, then they all are empty
                  class IdleBackend : public RecordingBackend {
                      std::atomic_bool interrupted{false};

                    public:
                      std::atomic_int empty{0};
                      RemoteRequest read_next_request() override {
                          while (!interrupted) {
                              std::this_thread::sleep_for(std::chrono::milliseconds(5));
                          }
                          ++empty;
                          return {std::string{}, std::string{}};
                      }
                      bool interrupt() override {
                          interrupted = true;
                          return true;
                      }
                  };
                  IdleBackend idle;
                  backend = &idle;
                  std::thread listener(RemoteListener::run);
                  std::this_thread::sleep_for(std::chrono::milliseconds(50));
                  EXPECT_TRUE(RemoteListener::stop(std::chrono::seconds(5)));
                  listener.join();
                  EXPECT_EQ(idle.empty, 1);
                  backend = nullptr;
              }),
              0);
}

/// A server that closes its connection must not end the servers that are writing to it
TEST(SignalHandlersTest, AWriteToAClosedConnectionFailsAndDoesNotEndTheServer) {
    EXPECT_EQ(run_in_child([] {
                  setup_signal_handlers();
                  int fds[2];
                  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
                  close(fds[1]);
                  EXPECT_EQ(write(fds[0], "x", 1), -1);
                  EXPECT_EQ(errno, EPIPE);
                  EXPECT_EQ(shutdown_thread, 0);
                  close(fds[0]);
              }),
              0);
}

TEST(StorageAllocatorTest, ARequestLargerThanTheMemoryIsCapped) {
    const off64_t huge = std::numeric_limits<off64_t>::max();
    const off64_t got  = computeAllocableMemQuota(huge);
    EXPECT_GT(got, 0);
    EXPECT_LT(got, huge);
    EXPECT_EQ(computeAllocableMemQuota(4096), 4096);
    EXPECT_EQ(computeAllocableMemQuota(-1), -1); // not a size: returned as it is
}
