#include <gtest/gtest.h>

#include <filesystem>
#include <string>

#include <libsyscall_intercept_hook_point.h>

#include "calf/SyscallLogger.h"

#include "broadcast_flush.hpp"
#include "capio_open.hpp"
#include "capio_process.hpp"
#include "capio_uring.hpp"
#include "copy_file_range.hpp"
#include "file_descriptor_table.hpp"
#include "file_object.hpp"
#include "path.hpp"
#include "path_resolver.hpp"
#include "process_state.hpp"
#include "test_client_requests.hpp"
#include "thread_context.hpp"
#include "write_cache.hpp"
#include "write_read_cache.hpp"

class RequestQueueCleaner : public ::testing::EmptyTestEventListener {
  public:
    void OnTestEnd(const ::testing::TestInfo & /*info*/) override {
        TestClientRequests::unlinkRequests();
    }
};

int main(int argc, char *argv[]) {
    SET_CALF_SYSCALL_HANDLER(syscall_no_intercept);
    // The death tests execute the test program again by argv[0], without a search in PATH
    std::string program = std::filesystem::read_symlink("/proc/self/exe");
    argv[0]             = program.data();
    ::testing::InitGoogleTest(&argc, argv);
    ::testing::UnitTest::GetInstance()->listeners().Append(new RequestQueueCleaner());
    return RUN_ALL_TESTS();
}