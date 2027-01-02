#include <gtest/gtest.h>

#include "calf/SyscallLogger.h"
#include "common/constants.hpp"
#include "common/env.hpp"

#include <chrono>
#include <climits>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <sys/uio.h>
#include <thread>
#include <unistd.h>

#include "handlers/capio_descriptor.hpp"
#include "handlers/capio_directory.hpp"
#include "handlers/capio_metadata.hpp"
#include "handlers/capio_open.hpp"
#include "handlers/capio_read.hpp"
#include "handlers/capio_seek.hpp"
#include "handlers/capio_stat.hpp"
#include "handlers/capio_write.hpp"
#include "syscall/capio_syscall_adapter.hpp"
#include "test_client_requests.hpp"
#include "utils/kernel.hpp"
#include "utils/path_resolver.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

class CapioCoverageTest : public testing::Test {
  protected:
    ProcessState *state                      = nullptr;
    ThreadContext *context                   = nullptr;
    ProcessState *previous_process_state     = nullptr;
    FileDescriptorTable *previous_fd_table   = nullptr;
    ThreadContext *previous_thread_context   = nullptr;
    Cache *previous_cache                    = nullptr;
    ClientRequests *previous_client_requests = nullptr;

    void SetUp() override {
        previous_process_state   = process_state;
        previous_fd_table        = fd_table;
        previous_thread_context  = thread_context;
        previous_cache           = cache;
        previous_client_requests = client_requests;

        state         = new ProcessState();
        process_state = state;
        fd_table      = &state->getFdTable();

        static long next_tid = 7000;
        context              = new ThreadContext(next_tid++);
        thread_context       = context;
        cache                = &context->getCache();
        client_requests      = &context->getRequests();
    }

    void TearDown() override {
        delete context;
        delete state;

        process_state   = previous_process_state;
        fd_table        = previous_fd_table;
        thread_context  = previous_thread_context;
        cache           = previous_cache;
        client_requests = previous_client_requests;
    }

    static void writeStatReply(const struct stat &st) {
        TestClientRequests::responses().write(reinterpret_cast<const off_t *>(&st), sizeof(st));
    }

    static void writeReply(const off_t value) { TestClientRequests::responses().write(&value); }

    static std::filesystem::path outsideDirectory() {
        for (const auto &base :
             {std::filesystem::temp_directory_path(), std::filesystem::path("/var/tmp"),
              std::filesystem::path("/dev/shm")}) {
            if (!PathResolver::isCapioPath(base)) {
                return base;
            }
        }
        return {};
    }

    CPResult_t withReplies(const int count, std::function<void(int)> reply,
                           std::function<CPResult_t()> call) {
        std::thread responder([this, count, reply] {
            DISABLE_LOGGER();
            thread_context  = context;
            cache           = &context->getCache();
            client_requests = &context->getRequests();
            char request[CAPIO_REQ_MAX_SIZE];
            for (int i = 0; i < count; ++i) {
                TestClientRequests::requests().read(request);
                reply(i);
            }
        });
        auto result = call();
        responder.join();
        return result;
    }
};

TEST_F(CapioCoverageTest, SeekHandlesOffsetsAndSparseRequests) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "seek";
    fd_table->add(3, path.native(), 10, 100, O_RDWR, false);

    off_t response = 0;
    auto result    = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 20, SEEK_SET); });
    EXPECT_EQ(result.value_or(-999), 20);
    EXPECT_EQ(CapioSeek::lseek(3, -1, SEEK_SET).value_or(-999), -EINVAL);
    result = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 5, SEEK_CUR); });
    EXPECT_EQ(result.value_or(-999), 25);
    fd_table->setOffset(3, 0);
    EXPECT_EQ(CapioSeek::lseek(3, -1, SEEK_CUR).value_or(-999), -EINVAL);
    fd_table->setOffset(3, std::numeric_limits<off64_t>::max());
    EXPECT_EQ(CapioSeek::lseek(3, 1, SEEK_CUR).value_or(-999), -EINVAL);
    EXPECT_EQ(CapioSeek::lseek(3, 0, 42).value_or(-999), -EINVAL);
    EXPECT_FALSE(CapioSeek::lseek(99, 0, SEEK_SET).has_value());

    struct stat file{};
    file.st_size = 100;
    result       = withReplies(
        2,
        [&file, &response](int i) {
            if (i == 0) {
                writeStatReply(file);
            } else {
                writeReply(response);
            }
        },
        [&] { return CapioSeek::lseek(3, -5, SEEK_END); });
    EXPECT_EQ(result.value_or(-999), 95);

    file.st_size = CAPIO_REPLY_SERVER_LOST;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioSeek::lseek(3, 0, SEEK_END); });
    EXPECT_EQ(result.value_or(-999), -EIO);

    file.st_size = 100;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioSeek::lseek(3, -200, SEEK_END); });
    EXPECT_EQ(result.value_or(-999), -EINVAL);

    response = 30;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 0, SEEK_DATA); });
    EXPECT_EQ(result.value_or(-999), 30);
    response = -1;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 30, SEEK_DATA); });
    EXPECT_EQ(result.value_or(-999), -ENXIO);

    response = 40;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 0, SEEK_HOLE); });
    EXPECT_EQ(result.value_or(-999), 40);
    response = -1;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 40, SEEK_HOLE); });
    EXPECT_EQ(result.value_or(-999), -ENXIO);
}

TEST_F(CapioCoverageTest, StatHandlesMetadataAndServerFailures) {
    DISABLE_LOGGER();
    const auto path    = PathResolver::capioDir() / "stat_metadata";
    const auto outside = outsideDirectory();
    ASSERT_FALSE(outside.empty());
    fd_table->add(3, path.native(), 0, 5000, O_RDWR, false);
    process_state->setCurrentDir(PathResolver::capioDir());

    struct stat file{};
    file.st_mode = S_IFREG | 0600;
    file.st_size = 5000;
    struct stat out{};
    auto result = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::stat(path.c_str(), &out); });
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, 0);
    EXPECT_EQ(out.st_size, 5000);
    EXPECT_EQ(out.st_dev, 100);

    file.st_mode = S_IFDIR | 0700;
    file.st_size = 123;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::lstat(path.c_str(), &out); });
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, 0);
    EXPECT_EQ(out.st_size, 4096);

    file.st_size = -1;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::stat(path.c_str(), &out); });
    EXPECT_EQ(result.value_or(-999), -ENOENT);
    file.st_size = CAPIO_REPLY_SERVER_LOST;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::stat(path.c_str(), &out); });
    EXPECT_EQ(result.value_or(-999), -EIO);
    file.st_size = CAPIO_REPLY_EXCLUDED;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::stat(path.c_str(), &out); });
    EXPECT_FALSE(result.has_value());

    file.st_size = 5000;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::stat(path.c_str(), nullptr); });
    EXPECT_EQ(result.value_or(-999), -EFAULT);
    EXPECT_FALSE(CapioStat::stat(nullptr, &out).has_value());
    EXPECT_FALSE(CapioStat::lstat(nullptr, &out).has_value());
    EXPECT_FALSE(CapioStat::stat(outside.c_str(), &out).has_value());

    file.st_mode = S_IFREG | 0600;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); }, [&] { return CapioStat::fstat(3, &out); });
    EXPECT_EQ(result.value_or(-999), 0);
    file.st_size = -1;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); }, [&] { return CapioStat::fstat(3, &out); });
    EXPECT_EQ(result.value_or(-999), -ENOENT);
    file.st_size = CAPIO_REPLY_SERVER_LOST;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); }, [&] { return CapioStat::fstat(3, &out); });
    EXPECT_EQ(result.value_or(-999), -EIO);
    file.st_size = 5000;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); }, [&] { return CapioStat::fstat(3, nullptr); });
    EXPECT_EQ(result.value_or(-999), -EFAULT);
    EXPECT_FALSE(CapioStat::fstat(99, &out).has_value());

    EXPECT_FALSE(CapioStat::fstatat(AT_FDCWD, nullptr, &out, 0).has_value());
    result = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::fstatat(3, nullptr, &out, AT_EMPTY_PATH); });
    EXPECT_EQ(result.value_or(-999), 0);

    struct statx statx{};
    result = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::statx(AT_FDCWD, path.c_str(), 0, STATX_BASIC_STATS, &statx); });
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, 0);
    EXPECT_EQ(statx.stx_size, 5000);
    EXPECT_FALSE(CapioStat::statx(AT_FDCWD, nullptr, 0, 0, &statx).has_value());
    EXPECT_FALSE(CapioStat::statx(AT_FDCWD, path.c_str(), 0, 0, nullptr).has_value());

    struct statfs fs{};
    result = CapioStat::fstatfs(3, &fs);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, 0);
    EXPECT_FALSE(CapioStat::fstatfs(99, &fs).has_value());
}

TEST_F(CapioCoverageTest, AccessHandlesServerRepliesAndPathFallbacks) {
    DISABLE_LOGGER();
    const auto path    = PathResolver::capioDir() / "access_stat";
    const auto outside = outsideDirectory();
    ASSERT_FALSE(outside.empty());
    process_state->setCurrentDir(PathResolver::capioDir());
    off_t response = 0;
    auto result    = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioStat::access(path.c_str(), F_OK); });
    EXPECT_EQ(result.value_or(-999), 0);
    response = -1;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioStat::access(path.c_str(), F_OK); });
    EXPECT_EQ(result.value_or(-999), -ENOENT);
    response = CAPIO_REPLY_EXCLUDED;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioStat::access(path.c_str(), F_OK); });
    EXPECT_FALSE(result.has_value());
    EXPECT_FALSE(CapioStat::faccessat(AT_FDCWD, outside.c_str(), F_OK, 0).has_value());
    EXPECT_FALSE(CapioStat::faccessat(999999, "relative", F_OK, 0).has_value());
}

TEST_F(CapioCoverageTest, StatAtResolvesPathsAndDirectoryDescriptors) {
    DISABLE_LOGGER();
    const auto capio   = PathResolver::capioDir();
    const auto outside = outsideDirectory();
    ASSERT_FALSE(outside.empty());

    struct stat file{};
    file.st_mode = S_IFREG | 0600;
    file.st_size = 5000;
    struct stat out{};
    struct statx statx{};

    process_state->setCurrentDir(outside);
    EXPECT_FALSE(CapioStat::stat("/proc/self/status", &out).has_value());
    EXPECT_EQ(CapioStat::stat("missing", &out).value_or(-999), -ENOENT);
    EXPECT_EQ(CapioStat::fstatat(AT_FDCWD, "missing", &out, 0).value_or(-999), -ENOENT);
    EXPECT_FALSE(CapioStat::fstatat(AT_FDCWD, "/proc/self/status", &out, 0).has_value());
    EXPECT_FALSE(CapioStat::fstatat(999999, "missing", &out, 0).has_value());
    EXPECT_EQ(CapioStat::statx(AT_FDCWD, "missing", 0, STATX_BASIC_STATS, &statx).value_or(-999),
              -ENOENT);
    EXPECT_FALSE(CapioStat::statx(999999, "missing", 0, STATX_BASIC_STATS, &statx).has_value());
    EXPECT_FALSE(CapioStat::faccessat(AT_FDCWD, "/proc/self/status", F_OK, 0).has_value());
    EXPECT_EQ(CapioStat::faccessat(AT_FDCWD, "missing", F_OK, 0).value_or(-999), -ENOENT);

    const auto directory = outside / ("capio_stat_at_" + std::to_string(getpid()));
    std::filesystem::remove_all(directory);
    ASSERT_TRUE(std::filesystem::create_directory(directory));
    const int dirfd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY);
    ASSERT_GE(dirfd, 0);
    fd_table->add(dirfd, (capio / "directory").native(), 0, 0, O_RDONLY | O_DIRECTORY, false);
    process_state->setCurrentDir(capio);

    const auto statReply = [&file](int) { writeStatReply(file); };
    auto result =
        withReplies(1, statReply, [&] { return CapioStat::fstatat(AT_FDCWD, "file", &out, 0); });
    EXPECT_EQ(result.value_or(-999), 0);
    result = withReplies(1, statReply, [&] { return CapioStat::fstatat(dirfd, "file", &out, 0); });
    EXPECT_EQ(result.value_or(-999), 0);
    result = withReplies(1, statReply, [&] {
        return CapioStat::statx(AT_FDCWD, "file", 0, STATX_BASIC_STATS, &statx);
    });
    EXPECT_EQ(result.value_or(-999), 0);
    result = withReplies(1, statReply, [&] {
        return CapioStat::statx(dirfd, "file", 0, STATX_BASIC_STATS, &statx);
    });
    EXPECT_EQ(result.value_or(-999), 0);
    result = withReplies(
        1, [](int) { writeReply(0); },
        [&] { return CapioStat::faccessat(dirfd, "file", F_OK, 0); });
    EXPECT_EQ(result.value_or(-999), 0);

    result = withReplies(
        1, statReply, [&] { return CapioStat::fstatat(AT_FDCWD, nullptr, &out, AT_EMPTY_PATH); });
    EXPECT_EQ(result.value_or(-999), 0);
    result = withReplies(1, statReply,
                         [&] { return CapioStat::fstatat(dirfd, nullptr, &out, AT_EMPTY_PATH); });
    EXPECT_EQ(result.value_or(-999), 0);
    result = withReplies(1, statReply, [&] {
        return CapioStat::statx(AT_FDCWD, nullptr, AT_EMPTY_PATH, STATX_BASIC_STATS, &statx);
    });
    EXPECT_EQ(result.value_or(-999), 0);
    result = withReplies(1, statReply, [&] {
        return CapioStat::statx(dirfd, nullptr, AT_EMPTY_PATH, STATX_BASIC_STATS, &statx);
    });
    EXPECT_EQ(result.value_or(-999), 0);
    EXPECT_FALSE(
        CapioStat::statx(999999, nullptr, AT_EMPTY_PATH, STATX_BASIC_STATS, &statx).has_value());

    ::close(dirfd);
    std::filesystem::remove_all(directory);
}

TEST_F(CapioCoverageTest, DirectoryAndMetadataHandleFallbacks) {
    DISABLE_LOGGER();
    const auto capio   = PathResolver::capioDir();
    const auto outside = outsideDirectory();
    ASSERT_FALSE(outside.empty());

    EXPECT_FALSE(CapioMetadata::chmod("/proc/self/status", 0600).has_value());
    EXPECT_FALSE(CapioMetadata::fchmodat(999999, "relative", 0600).has_value());
    EXPECT_FALSE(
        CapioMetadata::fchownat(999999, "", getuid(), getgid(), AT_EMPTY_PATH).has_value());

    const auto metadata = (capio / "metadata").native();
    off_t response      = CAPIO_REPLY_EXCLUDED;
    auto result         = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioMetadata::chmod(metadata.c_str(), 0600); });
    EXPECT_FALSE(result.has_value());
    response = -1;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioMetadata::chmod(metadata.c_str(), 0600); });
    EXPECT_EQ(result.value_or(-999), -ENOENT);

    EXPECT_FALSE(CapioDirectory::mkdir("/proc/self/status", 0700).has_value());
    EXPECT_FALSE(CapioDirectory::rmdir("/proc/self/status").has_value());
    EXPECT_FALSE(CapioDirectory::unlink("/proc/self/status").has_value());
    EXPECT_FALSE(CapioDirectory::chdir("/proc/self/status").has_value());

    process_state->setCurrentDir(outside);
    EXPECT_FALSE(CapioDirectory::mkdir("missing", 0700).has_value());
    EXPECT_FALSE(CapioDirectory::rmdir("missing").has_value());
    EXPECT_FALSE(CapioDirectory::unlink("missing").has_value());
    EXPECT_LT(CapioDirectory::chdir("missing").value_or(0), 0);
    EXPECT_FALSE(CapioDirectory::mkdirAt(999999, "missing", 0700).has_value());
    EXPECT_FALSE(CapioDirectory::unlinkAt(999999, "missing", 0).has_value());

    process_state->setCurrentDir(capio);
    char cwd[PATH_MAX];
    EXPECT_EQ(CapioDirectory::getcwd(cwd, 1).value_or(-999), -ERANGE);

    response = CAPIO_REPLY_EXCLUDED;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioDirectory::rmdir((capio / "excluded").native()); });
    EXPECT_FALSE(result.has_value());
    response = 2;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioDirectory::rmdir((capio / "missing").native()); });
    EXPECT_EQ(result.value_or(-999), -ENOENT);
}

TEST_F(CapioCoverageTest, SyscallAdapterForwardsHostFilesToKernel) {
    DISABLE_LOGGER();
    auto base       = std::filesystem::temp_directory_path();
    const auto name = "capio_adapter_host_" + std::to_string(getpid());
    if (PathResolver::isCapioPath(base / name)) {
        base = "/var/tmp";
    }
    if (PathResolver::isCapioPath(base / name)) {
        base = "/dev/shm";
    }
    if (PathResolver::isCapioPath(base / name)) {
        GTEST_SKIP() << "No writable temporary directory outside CAPIO_DIR";
    }
    base /= name;
    std::filesystem::remove_all(base);
    ASSERT_TRUE(std::filesystem::create_directory(base));

    const auto file      = base / "file";
    const auto other     = base / "other";
    const auto new_file  = base / "new-file";
    const auto renamed   = base / "renamed";
    const auto directory = base / "directory";
    std::ofstream(file) << "x";
    std::ofstream{other};
    ASSERT_TRUE(std::filesystem::create_directory(directory));

    const int input  = ::open(file.c_str(), O_RDONLY);
    const int output = ::open(other.c_str(), O_RDWR);
    const int dirfd  = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY);
    ASSERT_GE(input, 0);
    ASSERT_GE(output, 0);
    ASSERT_GE(dirfd, 0);
    process_state->setCurrentDir(base);

    const auto rawPath = [](const std::filesystem::path &path) {
        return reinterpret_cast<long>(path.c_str());
    };
    const auto expectKernel = [](const CPResult_t &result) { EXPECT_FALSE(result.has_value()); };
    char buffer[16]{};
    char cwd[PATH_MAX]{};
    struct iovec iov = {buffer, sizeof(buffer)};

    expectKernel(CapioSyscallAdapter::access(rawPath(file), F_OK, 0, 0, 0, 0));
    expectKernel(CapioSyscallAdapter::chmod(rawPath(file), 0600, 0, 0, 0, 0));
    expectKernel(CapioSyscallAdapter::fchmodat(AT_FDCWD, rawPath(file), 0600, 0, 0, 0));
    expectKernel(CapioSyscallAdapter::fchmod(output, 0600, 0, 0, 0, 0));
    expectKernel(CapioSyscallAdapter::fchown(output, getuid(), getgid(), 0, 0, 0));

    expectKernel(CapioSyscallAdapter::closeRange(input, input, 0, 0, 0, 0));
    expectKernel(CapioSyscallAdapter::copyFileRange(input, 0, output, 0, 1, 0));
    expectKernel(CapioSyscallAdapter::splice(input, 0, output, 1, 0, 0));
    expectKernel(CapioSyscallAdapter::sendfile(output, input, 0, 1, 0, 0));
    expectKernel(CapioSyscallAdapter::dup(input, 0, 0, 0, 0, 0));
    expectKernel(CapioSyscallAdapter::dup2(input, output, 0, 0, 0, 0));

    expectKernel(CapioSyscallAdapter::getcwd(reinterpret_cast<long>(cwd), sizeof(cwd), 0, 0, 0, 0));
    expectKernel(CapioSyscallAdapter::mkdir(rawPath(base / "new-directory"), 0700, 0, 0, 0, 0));
    expectKernel(CapioSyscallAdapter::rmdir(rawPath(directory), 0, 0, 0, 0, 0));
    expectKernel(CapioSyscallAdapter::unlink(rawPath(other), 0, 0, 0, 0, 0));
    expectKernel(CapioSyscallAdapter::rename(rawPath(file), rawPath(renamed), 0, 0, 0, 0));
    expectKernel(
        CapioSyscallAdapter::renameAt2(AT_FDCWD, rawPath(file), AT_FDCWD, rawPath(renamed), 0, 0));
    expectKernel(CapioSyscallAdapter::creat(rawPath(new_file), 0600, 0, 0, 0, 0));

    expectKernel(
        CapioSyscallAdapter::read(input, reinterpret_cast<long>(buffer), sizeof(buffer), 0, 0, 0));
    expectKernel(
        CapioSyscallAdapter::pread(input, reinterpret_cast<long>(buffer), sizeof(buffer), 0, 0, 0));
    expectKernel(CapioSyscallAdapter::preadv(input, reinterpret_cast<long>(&iov), 1, 0, 0, 0));
    expectKernel(CapioSyscallAdapter::write(output, reinterpret_cast<long>(buffer), sizeof(buffer),
                                            0, 0, 0));

    const auto previous = std::filesystem::current_path();
    EXPECT_EQ(CapioSyscallAdapter::chdir(rawPath(base), 0, 0, 0, 0, 0).value_or(-999), 0);
    EXPECT_EQ(CapioSyscallAdapter::fchdir(dirfd, 0, 0, 0, 0, 0).value_or(-999), 0);
    EXPECT_EQ(::chdir(previous.c_str()), 0);
    process_state->setCurrentDir(previous);

    const auto mask = ::umask(0);
    ::umask(mask);
    EXPECT_EQ(CapioSyscallAdapter::umask(mask, 0, 0, 0, 0, 0).value_or(-999),
              static_cast<long>(mask));

    ::close(input);
    ::close(output);
    ::close(dirfd);
    std::filesystem::remove_all(base);
}

TEST_F(CapioCoverageTest, KernelWrappersUseValidHostFiles) {
    DISABLE_LOGGER();
    const auto base = outsideDirectory();
    ASSERT_FALSE(base.empty());
    const auto directory = base / ("capio_kernel_" + std::to_string(getpid()));
    std::filesystem::remove_all(directory);
    ASSERT_TRUE(std::filesystem::create_directory(directory));

    const auto file = directory / "file";
    std::ofstream(file) << "abc";
    const int dirfd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY);
    const int fd    = ::open(file.c_str(), O_RDWR);
    ASSERT_GE(dirfd, 0);
    ASSERT_GE(fd, 0);

    char buffer[PATH_MAX]{};
    EXPECT_EQ(Kernel::fdPath(fd, nullptr, 0), -EINVAL);
    EXPECT_EQ(Kernel::fdPath(fd, buffer, 0), -EINVAL);
    EXPECT_EQ(Kernel::faccessAt(AT_FDCWD, file.c_str(), F_OK), 0);

    struct statx statx{};
#ifdef SYS_statx
    const long result = Kernel::statx(AT_FDCWD, file.c_str(), 0, STATX_BASIC_STATS, &statx);
    EXPECT_TRUE(result == 0 || result == -ENOSYS);
#endif

    const int target = ::open(file.c_str(), O_RDONLY);
    ASSERT_GE(target, 0);
    EXPECT_EQ(Kernel::dup3(fd, target, 0), target);
    EXPECT_EQ(Kernel::close(target), 0);

    EXPECT_EQ(Kernel::mkdirAt(dirfd, "mkdir", 0700), 0);
    EXPECT_EQ(Kernel::unlinkAt(dirfd, "mkdir", AT_REMOVEDIR), 0);
    std::ofstream(directory / "old") << "x";
    EXPECT_EQ(Kernel::renameAt2(dirfd, "old", dirfd, "renamed", 0), 0);
    EXPECT_TRUE(std::filesystem::exists(directory / "renamed"));
    std::ofstream(directory / "removed");
    EXPECT_EQ(Kernel::unlinkAt(dirfd, "removed", 0), 0);

    EXPECT_EQ(Kernel::getppid(), ::getppid());
    const mode_t mask = ::umask(0);
    ::umask(mask);
    EXPECT_EQ(Kernel::umask(mask), mask);

    ASSERT_EQ(::close(fd), 0);
    ASSERT_EQ(::close(dirfd), 0);
    std::filesystem::remove_all(directory);
}

TEST(CapioSyscallAdapterTest, BuildsDispatchTable) {
    const auto table = CapioSyscallAdapter::buildSyscallTable();
    ASSERT_FALSE(table.empty());
#ifdef SYS_read
    EXPECT_FALSE(CapioSyscallAdapter::isNotHandled(table[SYS_read]));
#endif
#ifdef SYS_getpid
    EXPECT_TRUE(CapioSyscallAdapter::isNotHandled(table[SYS_getpid]));
    EXPECT_FALSE(table[SYS_getpid](0, 0, 0, 0, 0, 0).has_value());
#endif
}

TEST_F(CapioCoverageTest, SyscallAdapterHandlesKernelFallbacks) {
    DISABLE_LOGGER();
    const auto outside_path = outsideDirectory();
    ASSERT_FALSE(outside_path.empty());
    const char *outside = outside_path.c_str();
    struct stat st{};
    struct statx statx{};
    struct statfs fs{};

    EXPECT_FALSE(
        CapioSyscallAdapter::faccessat(AT_FDCWD, reinterpret_cast<long>(outside), F_OK, 0, 0, 0)
            .has_value());
    EXPECT_EQ(CapioSyscallAdapter::chown(0, 0, 0, 0, 0, 0).value_or(-999), -EFAULT);
    EXPECT_EQ(CapioSyscallAdapter::fchownat(AT_FDCWD, 0, 0, 0, 0, 0).value_or(-999), -EFAULT);
    EXPECT_FALSE(CapioSyscallAdapter::dup3(7, 7, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::fcntl(99, F_GETFD, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::clone3(0, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::syncFileRange(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::ioctl(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::getdents(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::getdents64(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::mkdirAt(999999, reinterpret_cast<long>("relative"), 0700, 0, 0, 0)
            .has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::unlinkAt(999999, reinterpret_cast<long>("relative"), 0, 0, 0, 0)
            .has_value());
    EXPECT_FALSE(CapioSyscallAdapter::renameAt(999999, reinterpret_cast<long>("old"), 999999,
                                               reinterpret_cast<long>("new"), 0, 0)
                     .has_value());
    EXPECT_FALSE(CapioSyscallAdapter::lseek(99, 0, SEEK_SET, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::open(reinterpret_cast<long>(outside), O_RDONLY, 0, 0, 0, 0)
                     .has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::openAt(999999, reinterpret_cast<long>("relative"), O_RDONLY, 0, 0, 0)
            .has_value());
    EXPECT_FALSE(CapioSyscallAdapter::readv(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::writev(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::stat(0, reinterpret_cast<long>(&st), 0, 0, 0, 0).has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::lstat(0, reinterpret_cast<long>(&st), 0, 0, 0, 0).has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::fstat(99, reinterpret_cast<long>(&st), 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::fstatat(AT_FDCWD, 0, reinterpret_cast<long>(&st), 0, 0, 0)
                     .has_value());
    EXPECT_FALSE(CapioSyscallAdapter::statx(AT_FDCWD, 0, 0, 0, reinterpret_cast<long>(&statx), 0)
                     .has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::fstatfs(99, reinterpret_cast<long>(&fs), 0, 0, 0, 0).has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::getxattr(reinterpret_cast<long>(outside), 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::lgetxattr(reinterpret_cast<long>(outside), 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::fgetxattr(99, reinterpret_cast<long>("user.test"), 0, 0, 0, 0)
                     .has_value());
    EXPECT_FALSE(CapioSyscallAdapter::flistxattr(99, 0, 0, 0, 0, 0).has_value());
}
