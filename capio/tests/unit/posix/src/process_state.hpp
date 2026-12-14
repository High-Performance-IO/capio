#ifndef CAPIO_TEST_UNIT_POSIX_PROCESS_STATE_HPP
#define CAPIO_TEST_UNIT_POSIX_PROCESS_STATE_HPP

#include <gtest/gtest.h>

#include <filesystem>

#include <fcntl.h>

#include <string>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "calf/SyscallLogger.h"

#include "utils/process_state.hpp"

class ProcessStateTest : public testing::Test {
  protected:
    static void SetUpTestSuite() { new ProcessState(); }

    static void TearDownTestSuite() { delete process_state; }
};

TEST_F(ProcessStateTest, TheObjectIsReachedThroughTheGlobalPointers) {
    ProcessState *const shared       = process_state;
    FileDescriptorTable *const table = fd_table;
    {
        const ProcessState local;
        EXPECT_EQ(process_state, &local);
        EXPECT_NE(fd_table, table);
    }
    EXPECT_EQ(process_state, nullptr);
    EXPECT_EQ(fd_table, nullptr);
    process_state = shared;
    fd_table      = table;
}

TEST_F(ProcessStateTest, TheUmaskIsAppliedToTheModeOfANewFile) {
    const mode_t previous = syscall(SYS_umask, 0);
    syscall(SYS_umask, previous);
    EXPECT_EQ(process_state->creationMode(0100666), 0666 & ~previous);
    process_state->setUmask(01077);
    EXPECT_EQ(process_state->creationMode(0100666), 0600);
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

#endif // CAPIO_TEST_UNIT_POSIX_PROCESS_STATE_HPP
