#include <gtest/gtest.h>

#include "broadcast_flush.hpp"
#include "capio_process.hpp"
#include "copy_file_range.hpp"
#include "file_descriptor_table.hpp"
#include "path.hpp"
#include "path_resolver.hpp"
#include "process_state.hpp"
#include "write_cache.hpp"
#include "write_read_cache.hpp"

int main(int argc, char *argv[]) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}