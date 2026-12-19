#ifndef CAPIO_TEST_UNIT_POSIX_CAPIO_URING_HPP
#define CAPIO_TEST_UNIT_POSIX_CAPIO_URING_HPP

#include <gtest/gtest.h>

#include <cerrno>
#include <memory>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

#include <sys/syscall.h>
#include <sys/uio.h>

#include "common/constants.hpp"

#if defined(CAPIO_HAS_IO_URING) && defined(SYS_io_uring_setup)
#include <linux/io_uring.h>

#include "handlers/capio_uring.hpp"
#include "utils/common.hpp"
#include "utils/file_descriptor_table.hpp"
#include "utils/process_state.hpp"

/*
 * What CAPIO does for io_uring: the ring, the SQEs it serves and the ones it leaves to the kernel.
 * There is no server: the SQEs that the tests give CAPIO are the ones that need none.
 *
 * Tests that need a real ring skip when io_uring_setup fails, for example in a container with the
 * default seccomp profile.
 */
class UringTest : public testing::Test, protected CapioUring {
  protected:
    /// A descriptor number that nothing else of the tests uses
    static constexpr int CAPIO_FD = 901;

    /// A CAPIO file in the table of descriptors, for the length of a test
    struct CapioFd {
        CapioFd() { fd_table->add(CAPIO_FD, "/capio/uring_test.dat", 0, 0, O_RDWR, false); }
        ~CapioFd() {
            if (fd_table->contains(CAPIO_FD)) {
                fd_table->remove(CAPIO_FD);
            }
        }
    };

    /// A ring made by hand, to call what only a ring may: the failure of the kernel ring
    struct TestRing : CapioRing {
        using CapioRing::kernelFailPending;
        int memfd = -1;

        /// @return whether the kernel ring and the memory of the ring are set up
        bool prepare() {
            io_uring_params params{};
            if (setupKernel(8, params) < 0) {
                return false;
            }
            memfd = static_cast<int>(syscall(SYS_memfd_create, "capio_uring_test", 0));
            return memfd >= 0 && layout(&params, memfd);
        }

        ~TestRing() override {
            if (memfd >= 0) {
                close(memfd);
            }
        }
    };

    static void SetUpTestSuite() {
        process_state = new ProcessState();
        fd_table      = &process_state->getFdTable();
    }
    static void TearDownTestSuite() {
        delete process_state;
        process_state = nullptr;
        fd_table      = nullptr;
    }

    static io_uring_sqe sqeOf(const uint8_t opcode, const int fd, const uint64_t userData = 0) {
        io_uring_sqe sqe{};
        sqe.opcode    = opcode;
        sqe.fd        = fd;
        sqe.user_data = userData;
        return sqe;
    }

    /// Put @p sqes in the SQ of @p ring, as an application does, without submitting them
    static void queue(CapioRing &ring, const std::vector<io_uring_sqe> &sqes) {
        uint32_t tail = *ring.sqTail;
        for (const io_uring_sqe &sqe : sqes) {
            const uint32_t slot = tail & *ring.sqMask;
            ring.sqes[slot]     = sqe;
            if (!ring.noSqArray) {
                ring.sqArray[slot] = slot;
            }
            ++tail;
        }
        __atomic_store_n(ring.sqTail, tail, __ATOMIC_RELEASE);
    }

    /// The CQEs in the CQ of @p ring, which the application consumes
    static std::vector<io_uring_cqe> reap(CapioRing &ring) {
        std::vector<io_uring_cqe> cqes;
        uint32_t head       = *ring.cqHead;
        const uint32_t tail = __atomic_load_n(ring.cqTail, __ATOMIC_ACQUIRE);
        for (; head != tail; ++head) {
            cqes.push_back(ring.cqes[head & *ring.cqMask]);
        }
        __atomic_store_n(ring.cqHead, head, __ATOMIC_RELEASE);
        return cqes;
    }

    /// The result of the CQE with @p userData in @p cqes, or INT32_MIN if there is none
    static int32_t resOf(const std::vector<io_uring_cqe> &cqes, const uint64_t userData) {
        for (const io_uring_cqe &cqe : cqes) {
            if (cqe.user_data == userData) {
                return cqe.res;
            }
        }
        return INT32_MIN;
    }

    /// A ring set up as CAPIO sets it up (emulated, or @p passthrough: the kernel's)
    static std::shared_ptr<CapioRing> makeRing(int &fd, const bool passthrough,
                                               const unsigned flags = 0) {
        io_uring_params params{};
        params.flags         = flags;
        const CPResult_t res = setup(8, &params, passthrough);
        fd                   = res.has_value() ? static_cast<int>(*res) : -1;
        return fd >= 0 ? findRing(fd) : nullptr;
    }
};

#define MAKE_RING_OR_SKIP(ring, fd, passthrough)                                                   \
    const auto ring = makeRing(fd, passthrough);                                                   \
    if (ring == nullptr) {                                                                         \
        GTEST_SKIP() << "io_uring is not available";                                               \
    }

TEST_F(UringTest, ASetupWithFlagsCapioDoesNotServeIsRefused) {
    io_uring_params params{};
    params.flags = IORING_SETUP_SQPOLL;
    EXPECT_EQ(setup(4, &params, false), -EINVAL);
    EXPECT_EQ(setup(4, nullptr, false), -EINVAL);
}

TEST_F(UringTest, WhatCapioDoesNotServeOnItsFilesIsNotImplemented) {
    io_uring_sqe sqe{};
    int32_t res = 0;
    sqe.opcode  = IORING_OP_FADVISE;
    EXPECT_THROW(execute(&sqe, res), CapioUnimplementedException);
    sqe.opcode = IORING_OP_NOP;
    sqe.flags  = IOSQE_BUFFER_SELECT;
    EXPECT_THROW(execute(&sqe, res), CapioUnimplementedException);
}

TEST_F(UringTest, TheResultOfACqeIsTheValueOrTheNegatedError) {
    EXPECT_EQ(result(-ENOENT), -ENOENT);
    EXPECT_EQ(result(12), 12);
    // A descriptor closed by another thread after the routing
    EXPECT_EQ(result(CAPIO_TO_KERNEL), -EBADF);
}

TEST_F(UringTest, AReadOfACapioFileWaitsForTheBytesItReads) {
    const CapioFd capio;
    io_uring_sqe sqe = sqeOf(IORING_OP_READ, CAPIO_FD);
    sqe.off          = 100;
    sqe.len          = 20;
    FsPlan plan      = fsPlan(sqe);
    EXPECT_EQ(plan.action, FsAction::WAIT);
    EXPECT_EQ(plan.fd, CAPIO_FD);
    EXPECT_EQ(plan.offset, 100);
    EXPECT_EQ(plan.count, 20);

    // -1 is the offset of the descriptor
    sqe.off = static_cast<uint64_t>(-1);
    EXPECT_EQ(fsPlan(sqe).offset, -1);

    sqe.opcode = IORING_OP_READ_FIXED;
    EXPECT_EQ(fsPlan(sqe).action, FsAction::WAIT);
}

TEST_F(UringTest, AVectoredReadWaitsForTheBytesOfAllItsBuffers) {
    const CapioFd capio;
    iovec iov[3]      = {{nullptr, 4}, {nullptr, 0}, {nullptr, 6}};
    io_uring_sqe sqe  = sqeOf(IORING_OP_READV, CAPIO_FD);
    sqe.addr          = reinterpret_cast<uintptr_t>(iov);
    sqe.len           = 3;
    sqe.off           = 8;
    const FsPlan plan = fsPlan(sqe);
    EXPECT_EQ(plan.action, FsAction::WAIT);
    EXPECT_EQ(plan.offset, 8);
    EXPECT_EQ(plan.count, 10);
}

TEST_F(UringTest, ASpliceOrATeeOfACapioFileWaitsForWhatItTakes) {
    const CapioFd capio;
    io_uring_sqe sqe  = sqeOf(IORING_OP_SPLICE, -1);
    sqe.splice_fd_in  = CAPIO_FD;
    sqe.splice_off_in = 40;
    sqe.len           = 5;
    FsPlan plan       = fsPlan(sqe);
    EXPECT_EQ(plan.action, FsAction::WAIT);
    EXPECT_EQ(plan.fd, CAPIO_FD);
    EXPECT_EQ(plan.offset, 40);
    EXPECT_EQ(plan.count, 5);

    sqe.opcode = IORING_OP_TEE;
    EXPECT_EQ(fsPlan(sqe).offset, -1);

    // Out to a CAPIO file: a write, which waits for nothing
    sqe.opcode       = IORING_OP_SPLICE;
    sqe.fd           = CAPIO_FD;
    sqe.splice_fd_in = -1;
    EXPECT_EQ(fsPlan(sqe).action, FsAction::PASS);
}

TEST_F(UringTest, AWriteOfACapioFileGoesToTheKernelAsItIs) {
    const CapioFd capio;
    for (const uint8_t opcode : {IORING_OP_NOP, IORING_OP_WRITE, IORING_OP_WRITE_FIXED,
                                 IORING_OP_WRITEV, IORING_OP_FSYNC, IORING_OP_STATX}) {
        EXPECT_EQ(fsPlan(sqeOf(opcode, CAPIO_FD)).action, FsAction::PASS)
            << "opcode " << static_cast<int>(opcode);
    }
}

TEST_F(UringTest, WhatTheServerMustHearOfIsNotImplementedInTheFsVariant) {
    const CapioFd capio;
    for (const uint8_t opcode : {IORING_OP_CLOSE, IORING_OP_FADVISE, IORING_OP_OPENAT,
                                 IORING_OP_UNLINKAT, IORING_OP_MKDIRAT, IORING_OP_POLL_ADD}) {
        EXPECT_EQ(fsPlan(sqeOf(opcode, CAPIO_FD)).action, FsAction::UNIMPLEMENTED)
            << "opcode " << static_cast<int>(opcode);
    }
}

TEST_F(UringTest, WhatIsNotOfCapioGoesToTheKernelAsItIs) {
    const CapioFd capio;
    // Another descriptor
    EXPECT_EQ(fsPlan(sqeOf(IORING_OP_READ, CAPIO_FD + 1)).action, FsAction::PASS);
    EXPECT_EQ(fsPlan(sqeOf(IORING_OP_CLOSE, CAPIO_FD + 1)).action, FsAction::PASS);
    // A registered file is never a CAPIO file
    io_uring_sqe fixed = sqeOf(IORING_OP_CLOSE, CAPIO_FD);
    fixed.flags        = IOSQE_FIXED_FILE;
    EXPECT_EQ(fsPlan(fixed).action, FsAction::PASS);
}

TEST_F(UringTest, APassthroughRingIsTheKernelRingOfTheApplication) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, true)
    EXPECT_TRUE(ring->passthrough);
    EXPECT_EQ(ring->kernel.fd, fd);
    EXPECT_FALSE(ring->kernel.ownsFd);
    EXPECT_GE(ring->kernel.sqEntries, 8u);

    // enter goes to the kernel, which has the SQEs of the ring it was given
    queue(*ring, {sqeOf(IORING_OP_NOP, -1, 7)});
    EXPECT_EQ(ioUringEnter(fd, 1, 1, IORING_ENTER_GETEVENTS, UringWaitArg{}), CAPIO_TO_KERNEL);
    EXPECT_EQ(syscall(SYS_io_uring_enter, fd, 1, 1, IORING_ENTER_GETEVENTS, nullptr, 0), 1);
    const auto cqes = reap(*ring);
    ASSERT_EQ(cqes.size(), 1u);
    EXPECT_EQ(cqes[0].user_data, 7u);

    // The close of the ring is the one of the kernel: the application's descriptor is closed once
    EXPECT_EQ(fd_table->close(fd), 0);
    EXPECT_EQ(findRing(fd), nullptr);
    EXPECT_EQ(close(fd), -1);
    EXPECT_EQ(errno, EBADF);
}

TEST_F(UringTest, APassthroughRingRefusesWhatItCannotWatch) {
    io_uring_params params{};
    params.flags = IORING_SETUP_SQPOLL;
    EXPECT_EQ(setup(4, &params, true), -EINVAL);
    params.flags = IORING_SETUP_SQE128;
    EXPECT_EQ(setup(4, &params, true), -EINVAL);
    // The kernel answers for what is not CAPIO's
    EXPECT_EQ(setup(4, nullptr, true), CAPIO_TO_KERNEL);
    params.flags = 0;
    EXPECT_EQ(setup(0, &params, true), -EINVAL);
}

TEST_F(UringTest, APassthroughRingThatSubmitsWhatIsNotImplementedThrows) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, true)
    const CapioFd capio;
    queue(*ring, {sqeOf(IORING_OP_NOP, -1, 1), sqeOf(IORING_OP_CLOSE, CAPIO_FD, 2)});
    // The NOP alone is fine
    EXPECT_NO_THROW(fsGate(*ring, 1));
    EXPECT_THROW(fsGate(*ring, 2), CapioUnimplementedException);
    EXPECT_THROW(ioUringEnter(fd, 2, 0, 0, UringWaitArg{}), CapioUnimplementedException);
    EXPECT_EQ(fd_table->close(fd), 0);
}

TEST_F(UringTest, APassthroughRingWithoutAnSqArrayIsReadInOrder) {
    int fd          = -1;
    const auto ring = makeRing(fd, true, IORING_SETUP_NO_SQARRAY);
    if (ring == nullptr) {
        GTEST_SKIP() << "io_uring with NO_SQARRAY is not available";
    }
    const CapioFd capio;
    queue(*ring, {sqeOf(IORING_OP_NOP, -1, 1), sqeOf(IORING_OP_FADVISE, CAPIO_FD, 2)});
    EXPECT_THROW(fsGate(*ring, 2), CapioUnimplementedException);
    EXPECT_EQ(fd_table->close(fd), 0);
}

TEST_F(UringTest, ARegistrationOnAPassthroughRingGoesToTheKernel) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, true)
    const CapioFd capio;
    // CAPIO files cannot be registered, and the ring cannot be registered in itself
    int capio_fd = CAPIO_FD;
    EXPECT_THROW(ioUringRegister(fd, IORING_REGISTER_FILES, &capio_fd, 1),
                 CapioUnimplementedException);
    EXPECT_EQ(ioUringRegister(fd, IORING_REGISTER_RING_FDS, nullptr, 0), -EOPNOTSUPP);
    // Another file is the kernel's
    int other = open("/dev/null", O_RDONLY);
    ASSERT_GE(other, 0);
    EXPECT_EQ(ioUringRegister(fd, IORING_REGISTER_FILES, &other, 1), 0);
    EXPECT_EQ(ioUringRegister(fd, IORING_UNREGISTER_FILES, nullptr, 0), 0);
    close(other);
    EXPECT_EQ(fd_table->close(fd), 0);
}

TEST_F(UringTest, TheSqesOfAKernelRingThatCannotTakeThemCompleteWithAnError) {
    TestRing ring;
    if (!ring.prepare()) {
        GTEST_SKIP() << "io_uring is not available";
    }
    KernelRing &k = ring.kernel;
    // Two SQEs in the SQ of the kernel ring, which the kernel has not taken
    ring.kernelQueue(sqeOf(IORING_OP_NOP, -1, 11));
    ring.kernelQueue(sqeOf(IORING_OP_NOP, -1, 12));
    EXPECT_EQ(k.pending, 2u);
    EXPECT_EQ(k.inflight, 2u);

    ring.kernelFailPending(-EAGAIN);
    EXPECT_EQ(k.pending, 0u);
    EXPECT_EQ(k.inflight, 0u);
    EXPECT_EQ(*k.sqTail, *k.sqHead);
    const auto cqes = reap(ring);
    ASSERT_EQ(cqes.size(), 2u);
    EXPECT_EQ(resOf(cqes, 11), -EAGAIN);
    EXPECT_EQ(resOf(cqes, 12), -EAGAIN);
}

TEST_F(UringTest, TheWakeUpNopsOfCapioNeverReachTheApplication) {
    TestRing ring;
    if (!ring.prepare()) {
        GTEST_SKIP() << "io_uring is not available";
    }
    ring.kernelQueue(sqeOf(IORING_OP_NOP, -1, CapioRing::wakeUserData));
    ring.kernelQueue(sqeOf(IORING_OP_NOP, -1, 5));
    ring.kernelFailPending(-EIO);
    const auto cqes = reap(ring);
    ASSERT_EQ(cqes.size(), 1u);
    EXPECT_EQ(cqes[0].user_data, 5u);
}

TEST_F(UringTest, ASqeForTheKernelIsServedByItsRingAndItsCqeComesBack) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    queue(*ring, {sqeOf(IORING_OP_NOP, -1, 21)});
    EXPECT_EQ(ioUringEnter(fd, 1, 1, IORING_ENTER_GETEVENTS, UringWaitArg{}), 1);
    const auto cqes = reap(*ring);
    ASSERT_EQ(cqes.size(), 1u);
    EXPECT_EQ(cqes[0].user_data, 21u);
    EXPECT_EQ(cqes[0].res, 0);
    EXPECT_EQ(fd_table->close(fd), 0);
}

TEST_F(UringTest, ASqeForCapioIsServedInPlaceAndInOrderWithTheOthers) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    const CapioFd capio;
    queue(*ring, {sqeOf(IORING_OP_FSYNC, CAPIO_FD, 31), sqeOf(IORING_OP_NOP, -1, 33)});
    EXPECT_EQ(ioUringEnter(fd, 2, 2, IORING_ENTER_GETEVENTS, UringWaitArg{}), 2);
    const auto cqes = reap(*ring);
    EXPECT_EQ(resOf(cqes, 31), 0);
    EXPECT_EQ(resOf(cqes, 33), 0);
    EXPECT_EQ(fd_table->close(fd), 0);
}

TEST_F(UringTest, AChainOfCapioAndOtherFilesIsNotImplemented) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    const CapioFd capio;
    io_uring_sqe first = sqeOf(IORING_OP_FSYNC, CAPIO_FD, 51);
    first.flags        = IOSQE_IO_LINK;
    queue(*ring, {first, sqeOf(IORING_OP_FSYNC, 0, 52)});
    EXPECT_THROW(ioUringEnter(fd, 2, 0, 0, UringWaitArg{}), CapioUnimplementedException);
    EXPECT_EQ(fd_table->close(fd), 0);
}

TEST_F(UringTest, AnEnterWithFlagsItDoesNotKnowIsRefused) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    EXPECT_EQ(ioUringEnter(fd, 0, 0, 0x80000000u, UringWaitArg{}), -EINVAL);
    EXPECT_EQ(ioUringEnter(123456, 0, 0, 0, UringWaitArg{}), CAPIO_TO_KERNEL);
    EXPECT_EQ(fd_table->close(fd), 0);
}

TEST_F(UringTest, TheEventfdOfARingIsKeptAndForgotten) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    const int event = static_cast<int>(syscall(SYS_eventfd2, 0, 0));
    ASSERT_GE(event, 0);
    EXPECT_EQ(ioUringRegister(fd, IORING_REGISTER_EVENTFD, const_cast<int *>(&event), 1), 0);
    EXPECT_EQ(ring->eventfd, event);
    EXPECT_EQ(ioUringRegister(fd, IORING_UNREGISTER_EVENTFD, nullptr, 0), 0);
    EXPECT_EQ(ring->eventfd, -1);
    // The ring cannot be registered: the application would call enter with a number CAPIO lacks
    EXPECT_EQ(ioUringRegister(fd, IORING_REGISTER_RING_FDS, nullptr, 0), -EOPNOTSUPP);
    EXPECT_EQ(ioUringRegister(fd, IORING_UNREGISTER_RING_FDS, nullptr, 0), -EOPNOTSUPP);
    EXPECT_EQ(ioUringRegister(654321, IORING_REGISTER_EVENTFD, nullptr, 0), CAPIO_TO_KERNEL);
    close(event);
    EXPECT_EQ(fd_table->close(fd), 0);
}

TEST_F(UringTest, TheKernelValidatesTheSizesOfARing) {
    int fd = -1;
    MAKE_RING_OR_SKIP(probe, fd, false)
    EXPECT_EQ(fd_table->close(fd), 0);

    io_uring_params params{};
    EXPECT_EQ(setup(0, &params, false), -EINVAL);

    // Rounded to a power of two, and the CQ twice the SQ
    const CPResult_t rounded = setup(5, &params, false);
    ASSERT_TRUE(rounded.has_value());
    EXPECT_EQ(params.sq_entries, 8u);
    EXPECT_EQ(params.cq_entries, 16u);
    EXPECT_EQ(fd_table->close(static_cast<int>(*rounded)), 0);

    // The size of the CQ is asked for
    params                 = {};
    params.flags           = IORING_SETUP_CQSIZE;
    params.cq_entries      = 30;
    const CPResult_t sized = setup(4, &params, false);
    ASSERT_TRUE(sized.has_value());
    EXPECT_EQ(params.sq_entries, 4u);
    EXPECT_EQ(params.cq_entries, 32u);
    const auto ring = findRing(static_cast<int>(*sized));
    ASSERT_NE(ring, nullptr);
    EXPECT_EQ(ring->cqEntries, 32u);
    EXPECT_EQ(*ring->cqRingEntries, 32u);
    EXPECT_EQ(fd_table->close(static_cast<int>(*sized)), 0);

    // A CQ smaller than the SQ, and a size past the limit without CLAMP, are refused
    params            = {};
    params.flags      = IORING_SETUP_CQSIZE;
    params.cq_entries = 2;
    EXPECT_EQ(setup(4, &params, false), -EINVAL);
    params = {};
    EXPECT_EQ(setup(1u << 20, &params, false), -EINVAL);
    params.flags             = IORING_SETUP_CLAMP;
    const CPResult_t clamped = setup(1u << 20, &params, false);
    ASSERT_TRUE(clamped.has_value());
    EXPECT_EQ(params.sq_entries, 32768u);
    EXPECT_EQ(fd_table->close(static_cast<int>(*clamped)), 0);
}

TEST_F(UringTest, ACqeThatDoesNotFitIsCountedAndTheOnesOfTheKernelWait) {
    io_uring_params params{};
    params.flags         = IORING_SETUP_CQSIZE;
    params.cq_entries    = 2;
    const CPResult_t res = setup(2, &params, false);
    if (!res.has_value() || *res < 0) {
        GTEST_SKIP() << "io_uring is not available";
    }
    const int fd    = static_cast<int>(*res);
    const auto ring = findRing(fd);
    ASSERT_NE(ring, nullptr);

    for (uint64_t user_data = 1; user_data <= 3; ++user_data) {
        ring->postCqe(user_data, static_cast<int32_t>(user_data));
    }
    EXPECT_EQ(ring->cqReady(), 2u);
    EXPECT_FALSE(ring->cqHasSpace());
    EXPECT_EQ(*ring->cqOverflow, 1u); // the third is dropped and counted

    // A CQE of the kernel stays in the CQ of the kernel while the CQ of the application is full
    KernelRing &k = ring->kernel;
    ring->kernelQueue(sqeOf(IORING_OP_NOP, -1, 99));
    ring->kernelFlush();
    syscall(SYS_io_uring_enter, k.fd, 0, 1, IORING_ENTER_GETEVENTS, nullptr, 0);
    ring->collect();
    EXPECT_NE(*k.cqHead, __atomic_load_n(k.cqTail, __ATOMIC_ACQUIRE));
    EXPECT_EQ(ring->cqReady(), 2u);
    EXPECT_EQ(*ring->sqFlags & IORING_SQ_CQ_OVERFLOW, IORING_SQ_CQ_OVERFLOW);

    // The application consumes one: the CQE of the kernel comes after the others
    EXPECT_EQ(ring->cqes[*ring->cqHead & *ring->cqMask].user_data, 1u);
    __atomic_store_n(ring->cqHead, *ring->cqHead + 1, __ATOMIC_RELEASE);
    ring->collect();
    EXPECT_EQ(*k.cqHead, __atomic_load_n(k.cqTail, __ATOMIC_ACQUIRE));
    EXPECT_EQ(ring->cqes[(*ring->cqTail - 1) & *ring->cqMask].user_data, 99u);
    EXPECT_EQ(fd_table->close(fd), 0);
}

TEST_F(UringTest, AChainOfTheKernelIsTheKernels) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    io_uring_sqe first = sqeOf(IORING_OP_NOP, -1, 61);
    first.flags        = IOSQE_IO_LINK;
    io_uring_sqe last  = sqeOf(IORING_OP_NOP, -1, 63);
    last.flags         = IOSQE_IO_DRAIN;
    queue(*ring, {first, sqeOf(IORING_OP_NOP, -1, 62), last});
    EXPECT_EQ(ioUringEnter(fd, 3, 3, IORING_ENTER_GETEVENTS, UringWaitArg{}), 3);
    const auto cqes = reap(*ring);
    EXPECT_EQ(resOf(cqes, 61), 0);
    EXPECT_EQ(resOf(cqes, 62), 0);
    EXPECT_EQ(resOf(cqes, 63), 0);
    EXPECT_EQ(fd_table->close(fd), 0);
}

TEST_F(UringTest, AChainThatReachesCapioIsNotImplemented) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    const CapioFd capio;
    // A kernel SQE linked to a CAPIO one
    io_uring_sqe nop = sqeOf(IORING_OP_NOP, -1, 71);
    nop.flags        = IOSQE_IO_LINK;
    queue(*ring, {nop, sqeOf(IORING_OP_FSYNC, CAPIO_FD, 72)});
    EXPECT_THROW(ioUringEnter(fd, 2, 0, 0, UringWaitArg{}), CapioUnimplementedException);
    EXPECT_EQ(fd_table->close(fd), 0);
}

TEST_F(UringTest, WhatNeedsAChainOrADrainOrASkippedCqeIsNotServedOnACapioFile) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    const CapioFd capio;
    for (const uint8_t flag : {IOSQE_IO_LINK, IOSQE_IO_HARDLINK, IOSQE_IO_DRAIN,
                               IOSQE_CQE_SKIP_SUCCESS, IOSQE_BUFFER_SELECT}) {
        io_uring_sqe sqe = sqeOf(IORING_OP_FSYNC, CAPIO_FD, 81);
        sqe.flags        = flag;
        int32_t res      = 0;
        EXPECT_THROW(execute(&sqe, res), CapioUnimplementedException)
            << "SQE flag " << static_cast<int>(flag);
    }
    // IOSQE_ASYNC changes nothing for an SQE that is served in place
    io_uring_sqe async = sqeOf(IORING_OP_FSYNC, CAPIO_FD, 82);
    async.flags        = IOSQE_ASYNC;
    int32_t res        = -1;
    EXPECT_TRUE(execute(&async, res));
    EXPECT_EQ(res, 0);
    EXPECT_EQ(fd_table->close(fd), 0);
}

#endif // SYS_io_uring_setup
#endif // CAPIO_TEST_UNIT_POSIX_CAPIO_URING_HPP
