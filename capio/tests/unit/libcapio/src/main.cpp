#include <gtest/gtest.h>

#include <cerrno>
#include <chrono>
#include <climits>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#include "capio/client.hpp"
#include "common/constants.hpp"
#include "common/dirent.hpp"

namespace {

bool waitForShm(const std::string &name, const std::chrono::seconds timeout) {
    const auto deadline    = std::chrono::steady_clock::now() + timeout;
    const std::string path = "/dev/shm/" + name;
    while (std::chrono::steady_clock::now() < deadline) {
        struct stat info{};
        if (::stat(path.c_str(), &info) == 0 && info.st_size > 0) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

void cleanupShm(const std::string &workflow) {
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator("/dev/shm", error)) {
        const std::string filename = entry.path().filename().string();
        if (filename.rfind(workflow, 0) == 0 || filename.rfind("sem." + workflow, 0) == 0) {
            std::filesystem::remove(entry.path(), error);
        }
    }
}

class LibCapioTest : public ::testing::Test {
  protected:
    static inline std::filesystem::path root_dir;
    static inline std::filesystem::path capio_dir;
    static inline std::filesystem::path outside_dir;
    static inline std::filesystem::path config_path;
    static inline std::string workflow_name;
    static inline pid_t server_pid = -1;

    static void SetUpTestSuite() {
        const std::string suffix =
            std::to_string(::getpid()) + "_" + (CapioClient::isMemoryVariant() ? "mem" : "fs");
        workflow_name = "CAPIO_LIBCAPIO_" + suffix;
        root_dir      = std::filesystem::temp_directory_path() / ("libcapio_test_" + suffix);
        capio_dir     = root_dir / "capio_dir";
        outside_dir   = root_dir / "outside";
        config_path   = root_dir / "conf.json";

        std::filesystem::remove_all(root_dir);
        std::filesystem::create_directories(capio_dir);
        std::filesystem::create_directories(outside_dir);

        {
            std::ofstream conf(config_path);
            conf << "{\"name\":\"" << workflow_name
                 << "\",\"IO_Graph\":[],\"exclude\":[\"/aNonExistingFile\",\"/\"]}\n";
        }

        ASSERT_EQ(::setenv("CAPIO_DIR", capio_dir.c_str(), 1), 0);
        ASSERT_EQ(::setenv("CAPIO_WORKFLOW_NAME", workflow_name.c_str(), 1), 0);
        ASSERT_EQ(::setenv("CAPIO_APP_NAME", "libcapio_test", 1), 0);
        ASSERT_EQ(::setenv("CALF_LOG_DIR", (root_dir / "logs").c_str(), 1), 0);

        cleanupShm(workflow_name);

        server_pid = ::fork();
        ASSERT_NE(server_pid, -1);
        if (server_pid == 0) {
            const std::string config_arg = "capiocl.config_path=" + config_path.string();
            const std::string root_arg   = "capio.root=" + capio_dir.string();
            if (CapioClient::isMemoryVariant()) {
                ::execl(CAPIO_SERVER_EXECUTABLE, CAPIO_SERVER_EXECUTABLE, "-o",
                        "capio.backend.selected=none", "-o", config_arg.c_str(), nullptr);
            } else {
                ::execl(CAPIO_SERVER_EXECUTABLE, CAPIO_SERVER_EXECUTABLE, "-o",
                        "capio.backend.selected=none", "-o", config_arg.c_str(), "-o",
                        root_arg.c_str(), nullptr);
            }
            ::_exit(127);
        }

        ASSERT_TRUE(waitForShm(workflow_name + "_" + SHM_COMM_CHAN_NAME, std::chrono::seconds(10)));
        CapioClient::connect();
        ASSERT_TRUE(CapioClient::isConnected());
    }

    static void TearDownTestSuite() {
        if (CapioClient::isConnected()) {
            CapioClient::disconnect();
        }
        if (server_pid > 0) {
            ::kill(server_pid, SIGTERM);
            int status = 0;
            ::waitpid(server_pid, &status, 0);
            server_pid = -1;
        }
        cleanupShm(workflow_name);
        std::error_code error;
        std::filesystem::remove_all(root_dir, error);
    }
};

TEST_F(LibCapioTest, PathClassificationAndCapioDir) {
    EXPECT_TRUE(CapioClient::isConnected());
    EXPECT_EQ(CapioClient::capioDir(), std::filesystem::canonical(capio_dir));

    const auto inside = capio_dir / "sample.bin";
    EXPECT_TRUE(CapioClient::isCapioPath(inside));
    EXPECT_EQ(CapioClient::capioPath(inside),
              (std::filesystem::canonical(capio_dir) / "sample.bin").string());

    EXPECT_FALSE(CapioClient::isCapioPath(outside_dir / "plain.txt"));
    EXPECT_FALSE(CapioClient::isCapioPath("/proc/self/stat"));
}

TEST_F(LibCapioTest, WriteReadSeekAppendAndStatInsideCapioDir) {
    const auto path = capio_dir / "io_roundtrip.dat";
    const long fd = CapioClient::open(path.c_str(), O_CREAT | O_RDWR | O_TRUNC, S_IRUSR | S_IWUSR);
    ASSERT_GE(fd, 0);
    EXPECT_TRUE(CapioClient::isCapioFd(static_cast<int>(fd)));
    EXPECT_TRUE(CapioClient::fdPath(static_cast<int>(fd)).has_value());

    const std::string first = "hello ";
    ASSERT_EQ(CapioClient::write(static_cast<int>(fd), first.data(), first.size()),
              static_cast<long>(first.size()));
    EXPECT_EQ(CapioClient::fsync(static_cast<int>(fd)), 0);
    EXPECT_EQ(CapioClient::fdatasync(static_cast<int>(fd)), 0);
    ASSERT_EQ(CapioClient::close(static_cast<int>(fd)), 0);
    EXPECT_FALSE(CapioClient::isCapioFd(static_cast<int>(fd)));

    // O_APPEND must position the offset at EOF even without syscall interception
    const long append_fd = CapioClient::open(path.c_str(), O_WRONLY | O_APPEND, 0);
    ASSERT_GE(append_fd, 0);
    const std::string second = "libcapio";
    ASSERT_EQ(CapioClient::write(static_cast<int>(append_fd), second.data(), second.size()),
              static_cast<long>(second.size()));
    CapioClient::flush();
    ASSERT_EQ(CapioClient::close(static_cast<int>(append_fd)), 0);

    struct stat info{};
    ASSERT_EQ(CapioClient::stat(path.c_str(), &info), 0);
    EXPECT_EQ(info.st_size, static_cast<off_t>(first.size() + second.size()));
    EXPECT_EQ(CapioClient::access(path.c_str(), F_OK), 0);

    const long read_fd = CapioClient::open(path.c_str(), O_RDONLY, 0);
    ASSERT_GE(read_fd, 0);
    struct stat fd_info{};
    ASSERT_EQ(CapioClient::fstat(static_cast<int>(read_fd), &fd_info), 0);
    EXPECT_EQ(fd_info.st_size, static_cast<off_t>(first.size() + second.size()));

    char buf[32]{};
    ASSERT_EQ(CapioClient::read(static_cast<int>(read_fd), buf, sizeof(buf)),
              static_cast<long>(first.size() + second.size()));
    EXPECT_EQ(std::string(buf, first.size() + second.size()), "hello libcapio");

    ASSERT_EQ(CapioClient::lseek(static_cast<int>(read_fd), 6, SEEK_SET), 6);
    char tail[16]{};
    ASSERT_EQ(CapioClient::read(static_cast<int>(read_fd), tail, sizeof(tail)),
              static_cast<long>(second.size()));
    EXPECT_EQ(std::string(tail, second.size()), "libcapio");

    ASSERT_EQ(CapioClient::close(static_cast<int>(read_fd)), 0);
    EXPECT_EQ(CapioClient::unlink(path.c_str()), 0);
}

TEST_F(LibCapioTest, VectoredIoDupAndDirectoryOperations) {
    const auto subdir = capio_dir / "nested";
    ASSERT_EQ(CapioClient::mkdir(subdir.c_str(), 0755), 0);

    const auto file = subdir / "vec.dat";
    const long fd   = CapioClient::creat(file.c_str(), 0644);
    ASSERT_GE(fd, 0);

    char p1[]            = "abc";
    char p2[]            = "1234";
    struct iovec wiov[2] = {{p1, 3}, {p2, 4}};
    ASSERT_EQ(CapioClient::writev(static_cast<int>(fd), wiov, 2), 7);

    const long dup_fd = CapioClient::dup(static_cast<int>(fd));
    ASSERT_GE(dup_fd, 0);
    EXPECT_TRUE(CapioClient::isCapioFd(static_cast<int>(dup_fd)));
    ASSERT_EQ(CapioClient::close(static_cast<int>(dup_fd)), 0);
    ASSERT_EQ(CapioClient::close(static_cast<int>(fd)), 0);

    const auto renamed = subdir / "vec_renamed.dat";
    ASSERT_EQ(CapioClient::rename(file.c_str(), renamed.c_str()), 0);

    const long rfd = CapioClient::open(renamed.c_str(), O_RDONLY, 0);
    ASSERT_GE(rfd, 0);
    char r1[3]{}, r2[4]{};
    struct iovec riov[2] = {{r1, sizeof(r1)}, {r2, sizeof(r2)}};
    ASSERT_EQ(CapioClient::readv(static_cast<int>(rfd), riov, 2), 7);
    EXPECT_EQ(std::string(r1, 3) + std::string(r2, 4), "abc1234");
    ASSERT_EQ(CapioClient::close(static_cast<int>(rfd)), 0);

    const long dir_fd = CapioClient::open(subdir.c_str(), O_RDONLY | O_DIRECTORY, 0);
    ASSERT_GE(dir_fd, 0);
    char dent_buf[4096]{};
    const long nread =
        CapioClient::getdents64(static_cast<int>(dir_fd), dent_buf, sizeof(dent_buf));
    ASSERT_GT(nread, 0);
    bool found = false;
    for (long pos = 0; pos < nread;) {
        const auto *entry = reinterpret_cast<const linux_dirent64 *>(dent_buf + pos);
        if (std::strcmp(entry->d_name, "vec_renamed.dat") == 0) {
            found = true;
        }
        pos += entry->d_reclen;
    }
    EXPECT_TRUE(found);
    ASSERT_EQ(CapioClient::close(static_cast<int>(dir_fd)), 0);

    EXPECT_EQ(CapioClient::chmod(renamed.c_str(), 0600), 0);
    EXPECT_EQ(CapioClient::unlink(renamed.c_str()), 0);
    EXPECT_EQ(CapioClient::rmdir(subdir.c_str()), 0);
}

TEST_F(LibCapioTest, NonInterceptionRulesForRootRemovalAndCrossBoundaryRename) {
    EXPECT_EQ(CapioClient::rmdir(capio_dir.c_str()), -EBUSY);
    EXPECT_EQ(CapioClient::unlink(capio_dir.c_str()), -EISDIR);
    EXPECT_EQ(CapioClient::open(nullptr, O_RDONLY), -EFAULT);

    const auto in_file  = capio_dir / "cross.dat";
    const auto out_file = outside_dir / "cross.dat";
    const long fd       = CapioClient::creat(in_file.c_str(), 0644);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(CapioClient::write(static_cast<int>(fd), "xy", 2), 2);
    ASSERT_EQ(CapioClient::close(static_cast<int>(fd)), 0);

    if (CapioClient::isMemoryVariant()) {
        EXPECT_EQ(CapioClient::rename(in_file.c_str(), out_file.c_str()), -EXDEV);
        EXPECT_EQ(CapioClient::unlink(in_file.c_str()), 0);
    } else {
        EXPECT_EQ(CapioClient::rename(in_file.c_str(), out_file.c_str()), 0);
        EXPECT_EQ(CapioClient::unlink(out_file.c_str()), 0);
    }
}

TEST_F(LibCapioTest, FallsBackToOsForPathsOutsideCapioDir) {
    const auto plain = outside_dir / "kernel_file.txt";
    const long fd = CapioClient::open(plain.c_str(), O_CREAT | O_RDWR | O_TRUNC, S_IRUSR | S_IWUSR);
    ASSERT_GE(fd, 0);
    EXPECT_FALSE(CapioClient::isCapioFd(static_cast<int>(fd)));

    const std::string data = "outside-capio";
    ASSERT_EQ(CapioClient::write(static_cast<int>(fd), data.data(), data.size()),
              static_cast<long>(data.size()));
    ASSERT_EQ(CapioClient::lseek(static_cast<int>(fd), 0, SEEK_SET), 0);

    char buf[32]{};
    ASSERT_EQ(CapioClient::read(static_cast<int>(fd), buf, sizeof(buf)),
              static_cast<long>(data.size()));
    EXPECT_EQ(std::string(buf, data.size()), data);
    ASSERT_EQ(CapioClient::close(static_cast<int>(fd)), 0);

    struct stat info{};
    ASSERT_EQ(CapioClient::stat(plain.c_str(), &info), 0);
    EXPECT_EQ(info.st_size, static_cast<off_t>(data.size()));
    EXPECT_EQ(CapioClient::unlink(plain.c_str()), 0);
}

TEST_F(LibCapioTest, ForkChildReactsSafelyAndReadsParentFile) {
    const auto path = capio_dir / "fork_shared.dat";
    const long fd   = CapioClient::creat(path.c_str(), 0644);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(CapioClient::write(static_cast<int>(fd), "forked", 6), 6);
    ASSERT_EQ(CapioClient::close(static_cast<int>(fd)), 0);

    CapioClient::forkPrepare();
    const pid_t child = ::fork();
    ASSERT_NE(child, -1);
    if (child == 0) {
        CapioClient::forkChild();
        const long cfd = CapioClient::open(path.c_str(), O_RDONLY, 0);
        if (cfd < 0) {
            ::_exit(1);
        }
        char buf[16]{};
        const long n = CapioClient::read(static_cast<int>(cfd), buf, sizeof(buf));
        CapioClient::close(static_cast<int>(cfd));
        CapioClient::disconnect();
        ::_exit((n == 6 && std::memcmp(buf, "forked", 6) == 0) ? 0 : 2);
    }

    CapioClient::forkParent(child);
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
    EXPECT_EQ(CapioClient::unlink(path.c_str()), 0);
}

} // namespace
