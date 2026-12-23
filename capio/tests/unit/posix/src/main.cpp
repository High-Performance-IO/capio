#include <gtest/gtest.h>

#include <filesystem>
#include <string>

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
#include "thread_context.hpp"
#include "write_cache.hpp"
#include "write_read_cache.hpp"

int main(int argc, char *argv[]) {
    // The death tests execute the test program again by argv[0], without a search in PATH
    std::string program = std::filesystem::read_symlink("/proc/self/exe");
    argv[0]             = program.data();
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}