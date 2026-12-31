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
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/constants.hpp"
#include "common/dirent.hpp"
#include "common/platform.hpp"
#include "libcapio.hpp"

namespace {

std::string g_self_executable;

class ShmHelper {
  public:
    static bool waitForShm(const std::string &name, const std::chrono::seconds timeout) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            const int fd = shm_open(name.c_str(), O_RDONLY, 0);
            if (fd != -1) {
                struct stat info{};
                const bool ready = ::fstat(fd, &info) == 0 && info.st_size > 0;
                ::close(fd);
                if (ready) {
                    return true;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    }

    static void cleanupShm(const std::string &workflow) {
#ifndef __APPLE__
        std::error_code error;
        for (const auto &entry : std::filesystem::directory_iterator("/dev/shm", error)) {
            const std::string filename = entry.path().filename().string();
            if (filename.rfind(workflow, 0) == 0 || filename.rfind("sem." + workflow, 0) == 0) {
                std::filesystem::remove(entry.path(), error);
            }
        }
#else
        static_cast<void>(workflow);
#endif
    }
};

class LibCapioTest : public ::testing::Test {
  protected:
    static inline std::filesystem::path root_dir;
    static inline std::filesystem::path capio_dir;
    static inline std::filesystem::path capio_link;
    static inline std::filesystem::path outside_dir;
    static inline std::filesystem::path config_path;
    static inline std::string workflow_name;
    static inline pid_t server_pid = -1;

    static void execServer() {
        const std::string config_arg = "capiocl.config_path=" + config_path.string();
        const std::string root_arg   = "capio.root=" + capio_dir.string();
        const bool has_build_bin     = ::access(CAPIO_SERVER_EXECUTABLE, X_OK) == 0;

        if (CapioClient::isMemoryVariant()) {
            if (has_build_bin) {
                ::execl(CAPIO_SERVER_EXECUTABLE, CAPIO_SERVER_EXECUTABLE, "-o",
                        "capio.backend.selected=none", "-o", config_arg.c_str(), nullptr);
            } else {
                ::execlp("capio_server", "capio_server", "-o", "capio.backend.selected=none", "-o",
                         config_arg.c_str(), nullptr);
            }
        } else {
            if (has_build_bin) {
                ::execl(CAPIO_SERVER_EXECUTABLE, CAPIO_SERVER_EXECUTABLE, "-o",
                        "capio.backend.selected=none", "-o", config_arg.c_str(), "-o",
                        root_arg.c_str(), nullptr);
            } else {
                ::execlp("capio_server", "capio_server", "-o", "capio.backend.selected=none", "-o",
                         config_arg.c_str(), "-o", root_arg.c_str(), nullptr);
            }
        }
        ::_exit(127);
    }

    static void SetUpTestSuite() {
        const std::string suffix =
            std::to_string(::getpid()) + "_" + (CapioClient::isMemoryVariant() ? "mem" : "fs");
        workflow_name = "CAPIO_LIBCAPIO_" + suffix;
        root_dir      = std::filesystem::temp_directory_path() / ("libcapio_test_" + suffix);
        capio_dir     = root_dir / "capio_dir";
        capio_link    = root_dir / "capio_link";
        outside_dir   = root_dir / "outside";
        config_path   = root_dir / "conf.json";

        std::filesystem::remove_all(root_dir);
        std::filesystem::create_directories(capio_dir);
        std::filesystem::create_directory_symlink(capio_dir, capio_link);
        std::filesystem::create_directories(outside_dir);

        {
            std::ofstream conf(config_path);
            conf << "{\"name\":\"" << workflow_name
                 << "\",\"IO_Graph\":[],\"exclude\":[\"/aNonExistingFile\",\"/\"]}\n";
        }

        ASSERT_EQ(::setenv("CAPIO_DIR", capio_link.c_str(), 1), 0);
        ASSERT_EQ(::setenv("CAPIO_WORKFLOW_NAME", workflow_name.c_str(), 1), 0);
        ASSERT_EQ(::setenv("CAPIO_APP_NAME", "libcapio_test", 1), 0);
        ASSERT_EQ(::setenv("CALF_LOG_DIR", (root_dir / "logs").c_str(), 1), 0);

        ShmHelper::cleanupShm(workflow_name);

        server_pid = ::fork();
        ASSERT_NE(server_pid, -1);
        if (server_pid == 0) {
            execServer();
        }

        ASSERT_TRUE(ShmHelper::waitForShm(workflow_name + "_" + SHM_COMM_CHAN_NAME,
                                          std::chrono::seconds(10)));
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
        ShmHelper::cleanupShm(workflow_name);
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
    EXPECT_EQ(CapioClient::capioPath(capio_link / "via_link.bin"),
              (std::filesystem::canonical(capio_dir) / "via_link.bin").string());

    EXPECT_FALSE(CapioClient::isCapioPath(""));
    EXPECT_FALSE(CapioClient::isCapioPath(outside_dir / "plain.txt"));
    EXPECT_FALSE(CapioClient::isCapioPath("/proc/self/stat"));
    EXPECT_FALSE(CapioClient::isCapioPath("bad_rel", 99999));

    const long dir_fd = CapioClient::open(capio_dir.c_str(), O_RDONLY | O_DIRECTORY, 0);
    ASSERT_GE(dir_fd, 0);
    EXPECT_EQ(CapioClient::capioPath("child.bin", static_cast<int>(dir_fd)),
              (std::filesystem::canonical(capio_dir) / "child.bin").string());
    ASSERT_EQ(CapioClient::close(static_cast<int>(dir_fd)), 0);

    const long out_dir_fd = CapioClient::open(outside_dir.c_str(), O_RDONLY | O_DIRECTORY, 0);
    ASSERT_GE(out_dir_fd, 0);
    EXPECT_FALSE(CapioClient::isCapioPath("outside_child.bin", static_cast<int>(out_dir_fd)));
    ASSERT_EQ(CapioClient::close(static_cast<int>(out_dir_fd)), 0);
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

    const auto total_size = static_cast<off_t>(first.size() + second.size());

    struct stat info{};
    ASSERT_EQ(CapioClient::stat(path.c_str(), &info), 0);
    EXPECT_EQ(info.st_size, total_size);

    struct stat linfo{};
    ASSERT_EQ(CapioClient::lstat(path.c_str(), &linfo), 0);
    EXPECT_EQ(linfo.st_size, total_size);

    struct statx sx{};
#ifndef __APPLE__
    ASSERT_EQ(CapioClient::statx(AT_FDCWD, path.c_str(), 0, STATX_SIZE, &sx), 0);
    EXPECT_EQ(static_cast<off_t>(sx.stx_size), total_size);
#else
    if (CapioClient::isMemoryVariant()) {
        ASSERT_EQ(CapioClient::statx(AT_FDCWD, path.c_str(), 0, STATX_SIZE, &sx), 0);
        EXPECT_EQ(static_cast<off_t>(sx.stx_size), total_size);
    } else {
        EXPECT_EQ(CapioClient::statx(AT_FDCWD, path.c_str(), 0, STATX_SIZE, &sx), -ENOSYS);
    }
#endif

    EXPECT_EQ(CapioClient::access(path.c_str(), F_OK), 0);
    EXPECT_EQ(CapioClient::faccessAt(AT_FDCWD, path.c_str(), R_OK, 0), 0);

    const long read_fd = CapioClient::open(path.c_str(), O_RDONLY, 0);
    ASSERT_GE(read_fd, 0);
    struct stat fd_info{};
    ASSERT_EQ(CapioClient::fstat(static_cast<int>(read_fd), &fd_info), 0);
    EXPECT_EQ(fd_info.st_size, total_size);

    struct stat empty_info{};
#ifndef __APPLE__
    ASSERT_EQ(CapioClient::fstatAt(static_cast<int>(read_fd), "", &empty_info, AT_EMPTY_PATH), 0);
    EXPECT_EQ(empty_info.st_size, total_size);
#else
    if (CapioClient::isMemoryVariant()) {
        ASSERT_EQ(CapioClient::fstatAt(static_cast<int>(read_fd), "", &empty_info, AT_EMPTY_PATH),
                  0);
        EXPECT_EQ(empty_info.st_size, total_size);
    }
#endif

    struct statfs fs_info{};
    EXPECT_EQ(CapioClient::fstatfs(static_cast<int>(read_fd), &fs_info), 0);

    char pbuf[8]{};
    struct iovec piov[1] = {{pbuf, 5}};
    if (CapioClient::isMemoryVariant()) {
        EXPECT_THROW(CapioClient::pread(static_cast<int>(read_fd), pbuf, 5, 6),
                     CapioUnsupportedError);
        EXPECT_THROW(CapioClient::preadv(static_cast<int>(read_fd), piov, 1, 6),
                     CapioUnsupportedError);
        EXPECT_THROW(CapioClient::syncFileRange(static_cast<int>(read_fd), 0, 0, 0),
                     CapioUnsupportedError);
    } else {
        ASSERT_EQ(CapioClient::pread(static_cast<int>(read_fd), pbuf, 5, 6), 5);
        EXPECT_EQ(std::string(pbuf, 5), "libca");
        std::memset(pbuf, 0, sizeof(pbuf));
        ASSERT_EQ(CapioClient::preadv(static_cast<int>(read_fd), piov, 1, 0), 5);
        EXPECT_EQ(std::string(pbuf, 5), "hello");
#ifndef __APPLE__
        EXPECT_EQ(CapioClient::syncFileRange(static_cast<int>(read_fd), 0, 0, 0), 0);
#else
        EXPECT_EQ(CapioClient::syncFileRange(static_cast<int>(read_fd), 0, 0, 0), -ENOSYS);
#endif
    }

    char buf[32]{};
    ASSERT_EQ(CapioClient::read(static_cast<int>(read_fd), buf, sizeof(buf)), total_size);
    EXPECT_EQ(std::string(buf, static_cast<size_t>(total_size)), "hello libcapio");

    ASSERT_EQ(CapioClient::lseek(static_cast<int>(read_fd), 6, SEEK_SET), 6);
    char tail[16]{};
    ASSERT_EQ(CapioClient::read(static_cast<int>(read_fd), tail, sizeof(tail)),
              static_cast<long>(second.size()));
    EXPECT_EQ(std::string(tail, second.size()), "libcapio");

    ASSERT_EQ(CapioClient::close(static_cast<int>(read_fd)), 0);
    EXPECT_EQ(CapioClient::unlink(path.c_str()), 0);
}

TEST_F(LibCapioTest, VectoredIoDescriptorsMetadataAndDirectories) {
    const auto subdir = capio_dir / "nested";
    ASSERT_EQ(CapioClient::mkdir(subdir.c_str(), 0755), 0);

    const long sub_dir_fd = CapioClient::open(subdir.c_str(), O_RDONLY | O_DIRECTORY, 0);
    ASSERT_GE(sub_dir_fd, 0);
    ASSERT_EQ(CapioClient::mkdirAt(static_cast<int>(sub_dir_fd), "inner", 0755), 0);

    const auto file = subdir / "vec.dat";
    const long fd   = CapioClient::creat(file.c_str(), 0644);
    ASSERT_GE(fd, 0);

    char p1[]            = "abc";
    char p2[]            = "1234";
    struct iovec wiov[2] = {{p1, 3}, {p2, 4}};
    ASSERT_EQ(CapioClient::writev(static_cast<int>(fd), wiov, 2), 7);

    // dup, dup2, dup3, fcntl, closeRange
    const long dup_fd = CapioClient::dup(static_cast<int>(fd));
    ASSERT_GE(dup_fd, 0);
    EXPECT_TRUE(CapioClient::isCapioFd(static_cast<int>(dup_fd)));

    const long fcntl_dup = CapioClient::fcntl(static_cast<int>(fd), F_DUPFD_CLOEXEC, 50);
    ASSERT_GE(fcntl_dup, 50);
    EXPECT_TRUE(CapioClient::isCapioFd(static_cast<int>(fcntl_dup)));
    EXPECT_NE(CapioClient::fcntl(static_cast<int>(fcntl_dup), F_GETFD, 0) & FD_CLOEXEC, 0);

    const int target_dup2 = static_cast<int>(fcntl_dup) + 1;
    ASSERT_EQ(CapioClient::dup2(static_cast<int>(fd), target_dup2), target_dup2);
    EXPECT_TRUE(CapioClient::isCapioFd(target_dup2));

    const int target_dup3 = target_dup2 + 1;
    ASSERT_EQ(CapioClient::dup3(static_cast<int>(fd), target_dup3, O_CLOEXEC), target_dup3);
    EXPECT_TRUE(CapioClient::isCapioFd(target_dup3));

#ifndef __APPLE__
    ASSERT_EQ(CapioClient::closeRange(static_cast<unsigned>(fcntl_dup),
                                      static_cast<unsigned>(target_dup3), 0),
              0);
#else
    EXPECT_EQ(CapioClient::closeRange(static_cast<unsigned>(fcntl_dup),
                                      static_cast<unsigned>(target_dup3), 0),
              -ENOSYS);
    ASSERT_EQ(CapioClient::close(static_cast<int>(fcntl_dup)), 0);
    ASSERT_EQ(CapioClient::close(target_dup2), 0);
    ASSERT_EQ(CapioClient::close(target_dup3), 0);
#endif
    EXPECT_FALSE(CapioClient::isCapioFd(static_cast<int>(fcntl_dup)));
    EXPECT_FALSE(CapioClient::isCapioFd(target_dup2));
    EXPECT_FALSE(CapioClient::isCapioFd(target_dup3));

    ASSERT_EQ(CapioClient::close(static_cast<int>(dup_fd)), 0);

    // Metadata and extended attributes on CAPIO fd and path
    EXPECT_EQ(CapioClient::fchmod(static_cast<int>(fd), 0640), 0);
    EXPECT_EQ(
        CapioClient::fchown(static_cast<int>(fd), static_cast<uid_t>(-1), static_cast<gid_t>(-1)),
        0);

    char xbuf[64]{};
    if (CapioClient::isMemoryVariant()) {
        EXPECT_THROW(
            CapioClient::fgetxattr(static_cast<int>(fd), "security.selinux", xbuf, sizeof(xbuf)),
            CapioUnsupportedError);
        EXPECT_EQ(CapioClient::fgetxattr(static_cast<int>(fd), "system.posix_acl_access", xbuf,
                                         sizeof(xbuf)),
                  -ENODATA);
        EXPECT_EQ(CapioClient::flistxattr(static_cast<int>(fd), xbuf, sizeof(xbuf)), -ENOTSUP);
    } else {
        EXPECT_LT(
            CapioClient::fgetxattr(static_cast<int>(fd), "security.selinux", xbuf, sizeof(xbuf)),
            0);
        EXPECT_GE(CapioClient::flistxattr(static_cast<int>(fd), xbuf, sizeof(xbuf)), 0);
    }

    ASSERT_EQ(CapioClient::close(static_cast<int>(fd)), 0);

    EXPECT_EQ(CapioClient::chmod(file.c_str(), 0600), 0);
    EXPECT_EQ(CapioClient::fchmodAt(static_cast<int>(sub_dir_fd), "vec.dat", 0644, 0), 0);
    EXPECT_EQ(CapioClient::chown(file.c_str(), static_cast<uid_t>(-1), static_cast<gid_t>(-1)), 0);
    EXPECT_EQ(CapioClient::fchownAt(static_cast<int>(sub_dir_fd), "vec.dat", static_cast<uid_t>(-1),
                                    static_cast<gid_t>(-1), 0),
              0);
    if (CapioClient::isMemoryVariant()) {
        EXPECT_EQ(CapioClient::getxattr(file.c_str(), "user.missing", xbuf, sizeof(xbuf)),
                  -ENOTSUP);
        EXPECT_EQ(CapioClient::lgetxattr(file.c_str(), "user.missing", xbuf, sizeof(xbuf)),
                  -ENOTSUP);
    } else {
        EXPECT_LT(CapioClient::getxattr(file.c_str(), "user.missing", xbuf, sizeof(xbuf)), 0);
        EXPECT_LT(CapioClient::lgetxattr(file.c_str(), "user.missing", xbuf, sizeof(xbuf)), 0);
    }

    // rename, renameAt, renameAt2
    const auto renamed = subdir / "vec_renamed.dat";
    ASSERT_EQ(CapioClient::rename(file.c_str(), renamed.c_str()), 0);
    ASSERT_EQ(CapioClient::renameAt(static_cast<int>(sub_dir_fd), "vec_renamed.dat",
                                    static_cast<int>(sub_dir_fd), "vec_final.dat"),
              0);
    const auto final_file = subdir / "vec_final.dat";

    const long rfd =
        CapioClient::openAt(static_cast<int>(sub_dir_fd), "vec_final.dat", O_RDONLY, 0);
    ASSERT_GE(rfd, 0);
    char r1[3]{}, r2[4]{};
    struct iovec riov[2] = {{r1, sizeof(r1)}, {r2, sizeof(r2)}};
    ASSERT_EQ(CapioClient::readv(static_cast<int>(rfd), riov, 2), 7);
    EXPECT_EQ(std::string(r1, 3) + std::string(r2, 4), "abc1234");
    ASSERT_EQ(CapioClient::close(static_cast<int>(rfd)), 0);

    // getdents64
    const long dir_fd = CapioClient::open(subdir.c_str(), O_RDONLY | O_DIRECTORY, 0);
    ASSERT_GE(dir_fd, 0);
    char dent_buf[4096]{};
    const long nread =
        CapioClient::getdents64(static_cast<int>(dir_fd), dent_buf, sizeof(dent_buf));
#ifndef __APPLE__
    ASSERT_GT(nread, 0);
#else
    if (CapioClient::isMemoryVariant()) {
        ASSERT_GT(nread, 0);
    } else {
        EXPECT_EQ(nread, -ENOSYS);
    }
#endif
    if (nread > 0) {
        bool found = false;
        for (long pos = 0; pos < nread;) {
            const auto *entry = reinterpret_cast<const linux_dirent64 *>(dent_buf + pos);
            if (std::strcmp(entry->d_name, "vec_final.dat") == 0) {
                found = true;
            }
            pos += entry->d_reclen;
        }
        EXPECT_TRUE(found);
    }
    ASSERT_EQ(CapioClient::close(static_cast<int>(dir_fd)), 0);

    // getdents (32-bit dirent API)
    const long dir_fd2 = CapioClient::open(subdir.c_str(), O_RDONLY | O_DIRECTORY, 0);
    ASSERT_GE(dir_fd2, 0);
    const long nread32 =
        CapioClient::getdents(static_cast<int>(dir_fd2), dent_buf, sizeof(dent_buf));
    EXPECT_TRUE(nread32 > 0 || nread32 == -ENOSYS);
    ASSERT_EQ(CapioClient::close(static_cast<int>(dir_fd2)), 0);

    EXPECT_EQ(CapioClient::unlinkAt(static_cast<int>(sub_dir_fd), "inner", AT_REMOVEDIR), 0);
    EXPECT_EQ(CapioClient::unlink(final_file.c_str()), 0);
    ASSERT_EQ(CapioClient::close(static_cast<int>(sub_dir_fd)), 0);
    EXPECT_EQ(CapioClient::rmdir(subdir.c_str()), 0);
}

TEST_F(LibCapioTest, WorkingDirectoryAndUmask) {
    char saved_cwd[PATH_MAX]{};
    ASSERT_GT(CapioClient::getcwd(saved_cwd, sizeof(saved_cwd)), 0);

    const auto subdir = capio_dir / "cwd_sub";
    ASSERT_EQ(CapioClient::mkdir(subdir.c_str(), 0755), 0);

    ASSERT_EQ(CapioClient::chdir(capio_dir.c_str()), 0);
    char cur_cwd[PATH_MAX]{};
    ASSERT_GT(CapioClient::getcwd(cur_cwd, sizeof(cur_cwd)), 0);
    EXPECT_EQ(std::filesystem::path(cur_cwd), CapioClient::capioDir());

    const long rel_fd = CapioClient::open("rel_from_cwd.dat", O_CREAT | O_RDWR | O_TRUNC, 0644);
    ASSERT_GE(rel_fd, 0);
    EXPECT_TRUE(CapioClient::isCapioFd(static_cast<int>(rel_fd)));
    ASSERT_EQ(CapioClient::close(static_cast<int>(rel_fd)), 0);
    ASSERT_EQ(CapioClient::unlink("rel_from_cwd.dat"), 0);

    const long sub_fd = CapioClient::open(subdir.c_str(), O_RDONLY | O_DIRECTORY, 0);
    ASSERT_GE(sub_fd, 0);
    ASSERT_EQ(CapioClient::fchdir(static_cast<int>(sub_fd)), 0);
    ASSERT_EQ(CapioClient::close(static_cast<int>(sub_fd)), 0);

    ASSERT_EQ(CapioClient::chdir(saved_cwd), 0);
    EXPECT_EQ(CapioClient::rmdir(subdir.c_str()), 0);

    const long old_mask = CapioClient::umask(0027);
    ASSERT_GE(old_mask, 0);
    EXPECT_EQ(CapioClient::umask(static_cast<mode_t>(old_mask)), 0027);
}

TEST_F(LibCapioTest, CopySendfileSpliceIoctlAndOutsideOsFallbacks) {
    // Copy between two CAPIO files via copyFileRange
    const auto src_capio = capio_dir / "copy_src.dat";
    const auto dst_capio = capio_dir / "copy_dst.dat";
    const long sfd       = CapioClient::open(src_capio.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0644);
    const long dfd       = CapioClient::open(dst_capio.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0644);
    ASSERT_GE(sfd, 0);
    ASSERT_GE(dfd, 0);

    const std::string payload = "copy-range-data";
    ASSERT_EQ(CapioClient::write(static_cast<int>(sfd), payload.data(), payload.size()),
              static_cast<long>(payload.size()));
    ASSERT_EQ(CapioClient::lseek(static_cast<int>(sfd), 0, SEEK_SET), 0);

    off_t in_off  = 0;
    off_t out_off = 0;
#ifndef __APPLE__
    ASSERT_EQ(CapioClient::copyFileRange(static_cast<int>(sfd), &in_off, static_cast<int>(dfd),
                                         &out_off, payload.size(), 0),
              static_cast<long>(payload.size()));

    char verify[32]{};
    ASSERT_EQ(CapioClient::lseek(static_cast<int>(dfd), 0, SEEK_SET), 0);
    ASSERT_EQ(CapioClient::read(static_cast<int>(dfd), verify, sizeof(verify)),
              static_cast<long>(payload.size()));
    EXPECT_EQ(std::string(verify, payload.size()), payload);
#else
    if (CapioClient::isMemoryVariant()) {
        ASSERT_EQ(CapioClient::copyFileRange(static_cast<int>(sfd), &in_off, static_cast<int>(dfd),
                                             &out_off, payload.size(), 0),
                  static_cast<long>(payload.size()));

        char verify[32]{};
        ASSERT_EQ(CapioClient::lseek(static_cast<int>(dfd), 0, SEEK_SET), 0);
        ASSERT_EQ(CapioClient::read(static_cast<int>(dfd), verify, sizeof(verify)),
                  static_cast<long>(payload.size()));
        EXPECT_EQ(std::string(verify, payload.size()), payload);
    } else {
        EXPECT_EQ(CapioClient::copyFileRange(static_cast<int>(sfd), &in_off, static_cast<int>(dfd),
                                             &out_off, payload.size(), 0),
                  -ENOSYS);
    }
#endif

    // sendfile & splice on CAPIO descriptors return -EINVAL in memory mode
    if (CapioClient::isMemoryVariant()) {
        EXPECT_EQ(CapioClient::sendfile(static_cast<int>(dfd), static_cast<int>(sfd), nullptr, 4),
                  -EINVAL);
        EXPECT_EQ(CapioClient::splice(static_cast<int>(sfd), nullptr, static_cast<int>(dfd),
                                      nullptr, 4, 0),
                  -EINVAL);
    } else {
        off_t sf_in = 0;
#ifndef __APPLE__
        EXPECT_EQ(CapioClient::sendfile(static_cast<int>(dfd), static_cast<int>(sfd), &sf_in, 4),
                  4);
#else
        EXPECT_EQ(CapioClient::sendfile(static_cast<int>(dfd), static_cast<int>(sfd), &sf_in, 4),
                  -ENOSYS);
#endif
    }

    ASSERT_EQ(CapioClient::close(static_cast<int>(sfd)), 0);
    ASSERT_EQ(CapioClient::close(static_cast<int>(dfd)), 0);
    EXPECT_EQ(CapioClient::unlink(src_capio.c_str()), 0);
    EXPECT_EQ(CapioClient::unlink(dst_capio.c_str()), 0);

    // Outside-CAPIO files exercise every libc/Kernel fallback path
    const auto out_src = outside_dir / "out_src.txt";
    const auto out_dst = outside_dir / "out_dst.txt";
    const long osfd    = CapioClient::open(out_src.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0644);
    const long odfd    = CapioClient::open(out_dst.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0644);
    ASSERT_GE(osfd, 0);
    ASSERT_GE(odfd, 0);
    EXPECT_FALSE(CapioClient::isCapioFd(static_cast<int>(osfd)));

    const std::string data = "outside-capio-fallback";
    ASSERT_EQ(CapioClient::write(static_cast<int>(osfd), data.data(), data.size()),
              static_cast<long>(data.size()));
    EXPECT_EQ(CapioClient::fsync(static_cast<int>(osfd)), 0);
    EXPECT_EQ(CapioClient::fdatasync(static_cast<int>(osfd)), 0);
#ifndef __APPLE__
    EXPECT_EQ(CapioClient::syncFileRange(static_cast<int>(osfd), 0, 0, 0), 0);
#else
    EXPECT_EQ(CapioClient::syncFileRange(static_cast<int>(osfd), 0, 0, 0), -ENOSYS);
#endif

    char pbuf[16]{};
    ASSERT_EQ(CapioClient::pread(static_cast<int>(osfd), pbuf, 7, 0), 7);
    EXPECT_EQ(std::string(pbuf, 7), "outside");

    struct iovec piov[1] = {{pbuf, 5}};
    ASSERT_EQ(CapioClient::preadv(static_cast<int>(osfd), piov, 1, 8), 5);
    EXPECT_EQ(std::string(pbuf, 5), "capio");

#ifndef __APPLE__
    off_t sf_off = 0;
    ASSERT_EQ(CapioClient::sendfile(static_cast<int>(odfd), static_cast<int>(osfd), &sf_off, 7), 7);

    off_t cfr_in  = 7;
    off_t cfr_out = 7;
    ASSERT_EQ(CapioClient::copyFileRange(static_cast<int>(osfd), &cfr_in, static_cast<int>(odfd),
                                         &cfr_out, data.size() - 7, 0),
              static_cast<long>(data.size() - 7));

    ASSERT_EQ(CapioClient::lseek(static_cast<int>(odfd), 0, SEEK_SET), 0);
    char out_verify[64]{};
    ASSERT_EQ(CapioClient::read(static_cast<int>(odfd), out_verify, sizeof(out_verify)),
              static_cast<long>(data.size()));
    EXPECT_EQ(std::string(out_verify, data.size()), data);

    // Pipe for splice and ioctl fallback
    int pipefds[2]{-1, -1};
    ASSERT_EQ(::pipe(pipefds), 0);
    ASSERT_EQ(CapioClient::lseek(static_cast<int>(osfd), 0, SEEK_SET), 0);
    ASSERT_EQ(CapioClient::splice(static_cast<int>(osfd), nullptr, pipefds[1], nullptr, 7, 0), 7);
    int avail = 0;
    EXPECT_EQ(CapioClient::ioctl(pipefds[0], FIONREAD, reinterpret_cast<long>(&avail)), 0);
    EXPECT_EQ(avail, 7);
    ASSERT_EQ(CapioClient::close(pipefds[0]), 0);
    ASSERT_EQ(CapioClient::close(pipefds[1]), 0);
#else
    off_t sf_off = 0;
    EXPECT_EQ(CapioClient::sendfile(static_cast<int>(odfd), static_cast<int>(osfd), &sf_off, 7),
              -ENOSYS);
    EXPECT_EQ(CapioClient::copyFileRange(static_cast<int>(osfd), nullptr, static_cast<int>(odfd),
                                         nullptr, 4, 0),
              -ENOSYS);
#endif

    // Outside-CAPIO metadata, xattr, statx, statfs, dup2/dup3/closeRange, getdents
    struct stat info{};
    ASSERT_EQ(CapioClient::stat(out_src.c_str(), &info), 0);
    EXPECT_EQ(info.st_size, static_cast<off_t>(data.size()));

    struct statx sx{};
#ifndef __APPLE__
    ASSERT_EQ(CapioClient::statx(AT_FDCWD, out_src.c_str(), 0, STATX_SIZE, &sx), 0);
    EXPECT_EQ(static_cast<off_t>(sx.stx_size), static_cast<off_t>(data.size()));
#else
    EXPECT_EQ(CapioClient::statx(AT_FDCWD, out_src.c_str(), 0, STATX_SIZE, &sx), -ENOSYS);
#endif

    struct statfs fs_info{};
    EXPECT_EQ(CapioClient::fstatfs(static_cast<int>(osfd), &fs_info), 0);
    EXPECT_EQ(CapioClient::fchmod(static_cast<int>(osfd), 0644), 0);
    EXPECT_EQ(CapioClient::fchmodAt(AT_FDCWD, out_src.c_str(), 0644, 0), 0);
    EXPECT_EQ(
        CapioClient::fchown(static_cast<int>(osfd), static_cast<uid_t>(-1), static_cast<gid_t>(-1)),
        0);
    EXPECT_EQ(CapioClient::fchownAt(AT_FDCWD, out_src.c_str(), static_cast<uid_t>(-1),
                                    static_cast<gid_t>(-1), 0),
              0);

    char xbuf[32]{};
    EXPECT_LT(CapioClient::getxattr(out_src.c_str(), "user.missing", xbuf, sizeof(xbuf)), 0);
    EXPECT_LT(CapioClient::lgetxattr(out_src.c_str(), "user.missing", xbuf, sizeof(xbuf)), 0);
    EXPECT_LT(CapioClient::fgetxattr(static_cast<int>(osfd), "user.missing", xbuf, sizeof(xbuf)),
              0);
    EXPECT_GE(CapioClient::flistxattr(static_cast<int>(osfd), xbuf, sizeof(xbuf)), 0);

    const long odir = CapioClient::open(outside_dir.c_str(), O_RDONLY | O_DIRECTORY, 0);
    ASSERT_GE(odir, 0);
    char dent_buf[4096]{};
#ifndef __APPLE__
    EXPECT_GT(CapioClient::getdents64(static_cast<int>(odir), dent_buf, sizeof(dent_buf)), 0);
#else
    EXPECT_EQ(CapioClient::getdents64(static_cast<int>(odir), dent_buf, sizeof(dent_buf)), -ENOSYS);
#endif
    const long od32 = CapioClient::getdents(static_cast<int>(odir), dent_buf, sizeof(dent_buf));
    EXPECT_TRUE(od32 >= 0 || od32 == -ENOSYS);
    ASSERT_EQ(CapioClient::close(static_cast<int>(odir)), 0);

    ASSERT_EQ(CapioClient::close(static_cast<int>(osfd)), 0);
    ASSERT_EQ(CapioClient::close(static_cast<int>(odfd)), 0);
    EXPECT_EQ(CapioClient::unlink(out_src.c_str()), 0);
    EXPECT_EQ(CapioClient::unlink(out_dst.c_str()), 0);
}

TEST_F(LibCapioTest, NonInterceptionRulesNullPointersAndDisconnectedFallback) {
    EXPECT_EQ(CapioClient::rmdir(capio_dir.c_str()), -EBUSY);
    EXPECT_EQ(CapioClient::unlink(capio_dir.c_str()), -EISDIR);

    // Null-pointer guards
    EXPECT_EQ(CapioClient::open(nullptr, O_RDONLY), -EFAULT);
    EXPECT_EQ(CapioClient::fstatAt(AT_FDCWD, nullptr, nullptr, 0), -EFAULT);
    EXPECT_EQ(CapioClient::statx(AT_FDCWD, nullptr, 0, 0, nullptr), -EFAULT);
    EXPECT_EQ(CapioClient::faccessAt(AT_FDCWD, nullptr, F_OK, 0), -EFAULT);
    EXPECT_EQ(CapioClient::fchmodAt(AT_FDCWD, nullptr, 0644, 0), -EFAULT);
    EXPECT_EQ(CapioClient::fchownAt(AT_FDCWD, nullptr, 0, 0, 0), -EFAULT);
    EXPECT_EQ(CapioClient::getxattr(nullptr, "user.a", nullptr, 0), -EFAULT);
    EXPECT_EQ(CapioClient::lgetxattr(nullptr, "user.a", nullptr, 0), -EFAULT);
    EXPECT_EQ(CapioClient::fgetxattr(0, nullptr, nullptr, 0), -EFAULT);
    EXPECT_EQ(CapioClient::mkdirAt(AT_FDCWD, nullptr, 0755), -EFAULT);
    EXPECT_EQ(CapioClient::unlinkAt(AT_FDCWD, nullptr, 0), -EFAULT);
    EXPECT_EQ(CapioClient::renameAt2(AT_FDCWD, nullptr, AT_FDCWD, "b", 0), -EFAULT);
    EXPECT_EQ(CapioClient::renameAt2(AT_FDCWD, "a", AT_FDCWD, nullptr, 0), -EFAULT);
    EXPECT_EQ(CapioClient::chdir(nullptr), -EFAULT);
    EXPECT_EQ(CapioClient::execve(nullptr, nullptr, nullptr), -EFAULT);

    // Failed execve returns negated errno
    char *const argv[] = {const_cast<char *>("missing"), nullptr};
    char *const envp[] = {nullptr};
    EXPECT_EQ(CapioClient::execve("/nonexistent_capio_binary_xyz", argv, envp), -ENOENT);

    // Cross-boundary rename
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

    // Idempotent connect is a no-op
    CapioClient::connect();
    EXPECT_TRUE(CapioClient::isConnected());
}

TEST(LibCapioDisconnectedTest, FallsBackToOsWhenDisconnectedAndChecksEnv) {
    ASSERT_FALSE(CapioClient::isConnected());
    EXPECT_EQ(CapioClient::disconnect(), -1);
    EXPECT_FALSE(CapioClient::isCapioPath("/tmp/anything"));
    EXPECT_FALSE(CapioClient::isCapioFd(0));

    const auto tmp =
        std::filesystem::temp_directory_path() / ("libcapio_disc_" + std::to_string(::getpid()));
    const long fd = CapioClient::open(tmp.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0644);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(CapioClient::write(static_cast<int>(fd), "ok", 2), 2);
    ASSERT_EQ(CapioClient::lseek(static_cast<int>(fd), 0, SEEK_SET), 0);
    char buf[4]{};
    ASSERT_EQ(CapioClient::read(static_cast<int>(fd), buf, sizeof(buf)), 2);
    EXPECT_EQ(std::string(buf, 2), "ok");
    ASSERT_EQ(CapioClient::close(static_cast<int>(fd)), 0);
    EXPECT_EQ(CapioClient::unlink(tmp.c_str()), 0);

    const char *prev        = std::getenv("CAPIO_DIR");
    const std::string saved = prev != nullptr ? std::string(prev) : std::string{};
    ASSERT_EQ(::unsetenv("CAPIO_DIR"), 0);
    EXPECT_THROW(CapioClient::connect(), std::runtime_error);
    if (!saved.empty()) {
        ASSERT_EQ(::setenv("CAPIO_DIR", saved.c_str(), 1), 0);
    }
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

TEST(CapioServerLifecycleTest, StartsRunsIoAndStopsOnlyAfterLastWorkflowClient) {
    if (std::getenv("CAPIO_LIBCAPIO_RUN_SERVER_TEST") == nullptr) {
        ASSERT_FALSE(g_self_executable.empty());
        const pid_t runner = ::fork();
        ASSERT_NE(runner, -1);
        if (runner == 0) {
            ::unsetenv("CAPIO_DIR");
            ::unsetenv("CAPIO_APP_NAME");
            ::unsetenv("CAPIO_WORKFLOW_NAME");
            ::setenv("CAPIO_LIBCAPIO_RUN_SERVER_TEST", "1", 1);
            std::string filter = "--gtest_filter=CapioServerLifecycleTest."
                                 "StartsRunsIoAndStopsOnlyAfterLastWorkflowClient";
            char *argv[]       = {g_self_executable.data(), filter.data(), nullptr};
            ::execvp(g_self_executable.c_str(), argv);
            ::_exit(127);
        }
        int rstatus = 0;
        ASSERT_EQ(::waitpid(runner, &rstatus, 0), runner);
        ASSERT_TRUE(WIFEXITED(rstatus));
        EXPECT_EQ(WEXITSTATUS(rstatus), 0);
        return;
    }

    ASSERT_FALSE(CapioClient::isConnected());
    const std::string suffix =
        std::to_string(::getpid()) + "_" + (CapioClient::isMemoryVariant() ? "mem" : "fs");
    const std::string wf = "CAPIO_LIBCAPIO_SRV_" + suffix;
    const auto base      = std::filesystem::temp_directory_path() / ("libcapio_srv_" + suffix);
    const auto dir       = base / "capio_dir";
    const auto conf      = base / "conf.json";

    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    ASSERT_TRUE(std::filesystem::create_directories(dir, ec));
    {
        std::ofstream out(conf);
        out << R"({"name": ")" << wf << R"(", "IO_Graph": []})";
    }

    // Verify missing executable fails cleanly without leaving client connected
    {
        CapioServer::Options bad;
        bad.capio_dir       = dir;
        bad.workflow_name   = wf;
        bad.executable      = "/nonexistent_capio_server_binary_xyz";
        bad.timeout_seconds = 2;
        EXPECT_THROW(CapioServer::start(bad), std::runtime_error);
        EXPECT_FALSE(CapioClient::isConnected());
        EXPECT_EQ(CapioServer::serverPid(), -1);
    }

    CapioServer::Options opts;
    opts.capio_dir       = dir;
    opts.app_name        = "libcapio_srv_test";
    opts.workflow_name   = wf;
    opts.executable      = ::access(CAPIO_SERVER_EXECUTABLE, X_OK) == 0
                               ? std::string(CAPIO_SERVER_EXECUTABLE)
                               : std::string("capio_server");
    opts.config_path     = conf.string();
    opts.timeout_seconds = 10;

    const pid_t srv = CapioServer::start(opts);
    ASSERT_GT(srv, 0);
    ASSERT_TRUE(CapioClient::isConnected());
    EXPECT_EQ(CapioServer::serverPid(), srv);

    const auto file = dir / "managed.dat";
    const long fd   = CapioClient::creat(file.c_str(), 0644);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(CapioClient::write(static_cast<int>(fd), "managed", 7), 7);
    ASSERT_EQ(CapioClient::close(static_cast<int>(fd)), 0);

    // Fork a second client process; parent stops first, child verifies server stays alive
    int parent_done[2]{-1, -1};
    int child_ready[2]{-1, -1};
    ASSERT_EQ(::pipe(parent_done), 0);
    ASSERT_EQ(::pipe(child_ready), 0);

    CapioClient::forkPrepare();
    const pid_t child = ::fork();
    ASSERT_NE(child, -1);
    if (child == 0) {
        ::close(parent_done[1]);
        ::close(child_ready[0]);
        CapioClient::forkChild();
        char ping = 'R';
        if (::write(child_ready[1], &ping, 1) != 1) {
            ::_exit(3);
        }
        ::close(child_ready[1]);

        char go = 0;
        if (::read(parent_done[0], &go, 1) != 1) {
            ::_exit(4);
        }
        ::close(parent_done[0]);

        // Server must still be alive because child holds the workflow lock
        const long cfd = CapioClient::open(file.c_str(), O_RDONLY, 0);
        char buf[16]{};
        const long n = cfd >= 0 ? CapioClient::read(static_cast<int>(cfd), buf, sizeof(buf)) : -1;
        if (cfd >= 0) {
            CapioClient::close(static_cast<int>(cfd));
        }
        CapioClient::unlink(file.c_str());
        CapioServer::stop(false);
        ::_exit((n == 7 && std::memcmp(buf, "managed", 7) == 0) ? 0 : 5);
    }

    ::close(parent_done[0]);
    ::close(child_ready[1]);
    CapioClient::forkParent(child);

    char ready = 0;
    ASSERT_EQ(::read(child_ready[0], &ready, 1), 1);
    ::close(child_ready[0]);

    // Parent leaves with stop_server=true while child still holds the lock
    CapioServer::stop(true);
    EXPECT_FALSE(CapioClient::isConnected());
    EXPECT_EQ(CapioServer::serverPid(), -1);
    EXPECT_FALSE(Platform::processStartTime(srv).empty());

    char go = 'G';
    ASSERT_EQ(::write(parent_done[1], &go, 1), 1);
    ::close(parent_done[1]);

    int cstatus = 0;
    ASSERT_EQ(::waitpid(child, &cstatus, 0), child);
    ASSERT_TRUE(WIFEXITED(cstatus));
    EXPECT_EQ(WEXITSTATUS(cstatus), 0);

    // Once the child (last client) exited, the server should have been stopped
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!Platform::processStartTime(srv).empty() &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const bool stopped = Platform::processStartTime(srv).empty();
    if (!stopped) {
        ::kill(srv, SIGKILL);
    }
    EXPECT_TRUE(stopped);

    // Switching workflow identity in the same process is rejected
    CapioServer::Options other = opts;
    other.workflow_name        = wf + "_OTHER";
    EXPECT_THROW(CapioServer::start(other), std::runtime_error);

    ShmHelper::cleanupShm(wf);
    std::filesystem::remove_all(base, ec);
}

} // namespace

int main(int argc, char **argv) {
    if (argc > 0 && argv[0] != nullptr) {
        const std::string arg0(argv[0]);
        g_self_executable =
            arg0.find('/') != std::string::npos ? std::filesystem::absolute(arg0).string() : arg0;
    }
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
