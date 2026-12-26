#ifndef CAPIO_TEST_UNIT_POSIX_PROCESS_STATE_HPP
#define CAPIO_TEST_UNIT_POSIX_PROCESS_STATE_HPP

#include <gtest/gtest.h>

#include <cstring>
#include <filesystem>

#include <fcntl.h>

#include <string>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "calf/SyscallLogger.h"

#include "common/constants.hpp"
#include "file_descriptor_table.hpp" // MockSyscalls, exitChild
#include "utils/process_state.hpp"

class ProcessStateTest : public testing::Test {
  protected:
    static void SetUpTestSuite() {
        process_state = new ProcessState();
        fd_table      = &process_state->getFdTable();
    }

    static void TearDownTestSuite() {
        delete process_state;
        process_state = nullptr;
        fd_table      = nullptr;
    }
};

// The pointers are set by who makes the object, not by the object
TEST_F(ProcessStateTest, MakingAndDestroyingAnObjectSetsNoGlobalPointer) {
    const ProcessState *const shared       = process_state;
    const FileDescriptorTable *const table = fd_table;
    {
        ProcessState local;
        EXPECT_NE(&local.getFdTable(), table);
        EXPECT_EQ(process_state, shared);
        EXPECT_EQ(fd_table, table);
    }
    EXPECT_EQ(process_state, shared);
    EXPECT_EQ(fd_table, table);
}

TEST_F(ProcessStateTest, TheUmaskIsAppliedToTheModeOfANewFile) {
    const mode_t previous = syscall(SYS_umask, 0);
    syscall(SYS_umask, previous);
    EXPECT_EQ(process_state->applyUmask(0100666), 0666 & ~previous);
    process_state->setUmask(01077);
    EXPECT_EQ(process_state->applyUmask(0100666), 0600);
    process_state->setUmask(previous);
}

TEST_F(ProcessStateTest, FlushingADescriptorKeepsItOpen) {
    const std::filesystem::path file =
        std::filesystem::temp_directory_path() / ("capio_state_" + std::to_string(getpid()));
    const int fd = open(file.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0600);
    ASSERT_NE(fd, -1);
    fd_table->add(fd, file, 0, 0, O_WRONLY, false);
    EXPECT_EQ(process_state->flushFd(fd), 0);
    EXPECT_NE(fcntl(fd, F_GETFD), -1);
    fd_table->setFlags(fd, O_RDONLY);
    EXPECT_EQ(process_state->flushFd(fd), 0);
    fd_table->remove(fd);
    close(fd);
    std::filesystem::remove(file);
}

TEST_F(ProcessStateTest, AnObjectThatIsNotAFileHasNothingToFlush) {
    constexpr int OBJECT_FD = 987; // only an entry of the table: never open
    fd_table->addObject(OBJECT_FD, std::make_shared<TestObject>());
    EXPECT_EQ(process_state->flushFd(OBJECT_FD), 0);
    fd_table->remove(OBJECT_FD);
}

// With no descriptor free for a copy, the data is synced instead
TEST_F(ProcessStateTest, FlushingReportsTheErrorOfTheFileSystem) {
    constexpr int fd = 1011; // only an entry of the table
    fd_table->add(fd, "/capio/f", 0, 0, O_WRONLY, false);
    {
        MockSyscalls system_calls;
        system_calls.results[SYS_dup]       = -EMFILE;
        system_calls.results[SYS_fdatasync] = -EIO;
        EXPECT_EQ(process_state->flushFd(fd), EIO);
        system_calls.results[SYS_fdatasync] = -EINTR;
        EXPECT_EQ(process_state->flushFd(fd), 0);
        system_calls.results[SYS_dup] = 1012;
        system_calls.result           = -ENOSPC; // what the close of the copy answers
        EXPECT_EQ(process_state->flushFd(fd), ENOSPC);
    }
    fd_table->remove(fd);
}

/*
 * CAPIO_APP_NAME is read once in a process: each of these runs in a child that executes the test
 * program again.
 */
class AppNameDeathTest : public testing::Test {
  protected:
    const char *const value = std::getenv("CAPIO_APP_NAME");
    const std::string previous{value == nullptr ? "" : value};

    void SetUp() override { GTEST_FLAG_SET(death_test_style, "threadsafe"); }

    void TearDown() override {
        if (value == nullptr) {
            unsetenv("CAPIO_APP_NAME");
        } else {
            setenv("CAPIO_APP_NAME", previous.c_str(), 1);
        }
    }
};

TEST_F(AppNameDeathTest, TheNameIsTheOneOfTheEnvironment) {
    setenv("CAPIO_APP_NAME", "an_app", 1);
    EXPECT_EXIT(exitChild(std::string(ProcessState::appName()) == "an_app" ? 0 : 1),
                testing::ExitedWithCode(0), "");
}

TEST_F(AppNameDeathTest, WithNoNameTheDefaultOneIsUsed) {
    unsetenv("CAPIO_APP_NAME");
    EXPECT_EXIT(exitChild(std::string(ProcessState::appName()) == CAPIO_DEFAULT_APP_NAME ? 0 : 1),
                testing::ExitedWithCode(0), "");
}

TEST_F(AppNameDeathTest, TheNameDoesNotFollowTheEnvironment) {
    setenv("CAPIO_APP_NAME", "an_app", 1);
    EXPECT_EXIT(
        {
            const char *const name = ProcessState::appName();
            // The string of getenv may be written over
            std::strcpy(std::getenv("CAPIO_APP_NAME"), "other");
            exitChild(std::string(name) == "an_app" ? 0 : 1);
        },
        testing::ExitedWithCode(0), "");
}

#endif // CAPIO_TEST_UNIT_POSIX_PROCESS_STATE_HPP
