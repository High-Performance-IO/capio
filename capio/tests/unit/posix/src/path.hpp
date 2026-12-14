#ifndef CAPIO_TEST_UNIT_POSIX_PATH_HPP
#define CAPIO_TEST_UNIT_POSIX_PATH_HPP

#include <gtest/gtest.h>

#include "common/path.hpp"

TEST(PathTest, ForbiddenPrefixes) {
    EXPECT_TRUE(is_forbidden_path("/proc/self/status"));
    EXPECT_TRUE(is_forbidden_path("/sys/kernel"));
    EXPECT_FALSE(is_forbidden_path("/capio/proc/f"));
}

TEST(PathTest, TokensOfCapioClAreForbidden) {
    EXPECT_TRUE(is_forbidden_path("/capio/.f.commit"));
    EXPECT_TRUE(is_forbidden_path("/capio/d/.f.home_node"));
    EXPECT_TRUE(is_forbidden_path(".f.commit")); // a directory entry
}

TEST(PathTest, OtherFilesAreNot) {
    EXPECT_FALSE(is_forbidden_path("/capio/.f.commit/g")); // inside a directory named so
    EXPECT_FALSE(is_forbidden_path("/capio/f"));
}

TEST(VirtualPathTest, APathIsNamedFromTheRoot) {
    EXPECT_EQ(virtual_path("/mnt/capio", "/mnt/capio"), "/");
    EXPECT_EQ(virtual_path("/mnt/capio/f", "/mnt/capio"), "/f");
    EXPECT_EQ(virtual_path("/mnt/capio/d/f", "/mnt/capio"), "/d/f");
    EXPECT_EQ(virtual_path("/d/f", "/"), "/d/f");
}

#endif // CAPIO_TEST_UNIT_POSIX_PATH_HPP
