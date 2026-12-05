#include "harness.hpp"

#include <sys/xattr.h>

/// @brief Whether a call of the getxattr family, which returned @p size, got "hello" in @p value
static testing::AssertionResult gotHello(const ssize_t size, const char *value) {
    if (size < 0) {
        return testing::AssertionFailure() << strerror(errno);
    }
    if (std::string(value, size) != "hello") {
        return testing::AssertionFailure() << "got " << std::string(value, size);
    }
    return testing::AssertionSuccess();
}

TEST(FsStreamingTest, TestAttributesComeFromTheKernelWithoutWaiting) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    for (const auto &path : {workflow.root / "outside", workflow.work / "f"}) {
        std::ofstream(path) << "x";
        if (setxattr(path.c_str(), "user.note", "hello", 5, 0) != 0) {
            GTEST_SKIP() << "no user extended attributes in " << workflow.root;
        }
    }
    // f is an uncommitted input of cons: an attribute does not depend on its data
    EXPECT_APP(workflow.run("cons", [] {
        char value[512];
        EXPECT_TRUE(gotHello(getxattr("../outside", "user.note", value, sizeof(value)), value));
        EXPECT_TRUE(gotHello(lgetxattr("../outside", "user.note", value, sizeof(value)), value));
        EXPECT_TRUE(gotHello(getxattr("f", "user.note", value, sizeof(value)), value));
        const int fd = open("f", O_RDONLY);
        ASSERT_NE(fd, -1);
        EXPECT_TRUE(gotHello(fgetxattr(fd, "user.note", value, sizeof(value)), value));
        const ssize_t size = flistxattr(fd, value, sizeof(value));
        ASSERT_GE(size, 0);
        Names names; // those of the user: the kernel and the file system may add others
        for (ssize_t at = 0; at < size; at += static_cast<ssize_t>(strlen(value + at)) + 1) {
            if (strncmp(value + at, "user.", 5) == 0) {
                names.insert(value + at);
            }
        }
        EXPECT_EQ(names, Names({"user.note"}));
        EXPECT_EQ(close(fd), 0);
    }));
}
