#ifndef CAPIO_TEST_UNIT_POSIX_URING_HPP
#define CAPIO_TEST_UNIT_POSIX_URING_HPP

#include <gtest/gtest.h>

#include <cerrno>
#include <memory>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

#include <linux/io_uring.h>
#include <sys/syscall.h>
#include <sys/uio.h>

#if defined(SYS_io_uring_setup)

#include "handlers/io_uring.hpp"

TEST(UringTest, ASetupWithFlagsCapioDoesNotServeIsRefused) {
    io_uring_params params{};
    params.flags = IORING_SETUP_SQPOLL;
    EXPECT_EQ(capio_io_uring_setup(4, &params, 1, false), -EINVAL);
    EXPECT_EQ(capio_io_uring_setup(4, nullptr, 1, false), -EINVAL);
}

TEST(UringTest, WhatCapioDoesNotServeOnItsFilesIsNotImplemented) {
    io_uring_sqe sqe{};
    int32_t res = 0;
    sqe.opcode  = IORING_OP_FADVISE;
    EXPECT_THROW(uring_capio_exec(&sqe, 1, res), CapioUnimplementedException);
    sqe.opcode = IORING_OP_NOP;
    sqe.flags  = IOSQE_BUFFER_SELECT;
    EXPECT_THROW(uring_capio_exec(&sqe, 1, res), CapioUnimplementedException);
}

TEST(UringTest, TheResultOfACqeIsTheValueOrTheNegatedError) {
    EXPECT_EQ(uring_result(-ENOENT), -ENOENT);
    EXPECT_EQ(uring_result(12), 12);
    // A descriptor closed by another thread after the routing
    EXPECT_EQ(uring_result(CAPIO_TO_KERNEL), -EBADF);
}

TEST(UringTest, TheTableKnowsTheRingsByTheirDescriptor) {
    RingTable table;
    EXPECT_EQ(table.find(5), nullptr);
    EXPECT_TRUE(table.fdsBetween(0, 100).empty());

    auto first = std::make_shared<CapioRing>();
    table.add(5, first);
    table.add(9, std::make_shared<CapioRing>());
    EXPECT_EQ(table.find(5), first);
    EXPECT_EQ(table.find(6), nullptr);
    auto between = table.fdsBetween(4, 8);
    EXPECT_EQ(between, std::vector<int>{5});

    // A ring left under a number is replaced
    auto second = std::make_shared<CapioRing>();
    table.add(5, second);
    EXPECT_EQ(table.find(5), second);
    EXPECT_EQ(first.use_count(), 1);

    EXPECT_TRUE(table.remove(5));
    EXPECT_FALSE(table.remove(5));
    EXPECT_EQ(table.find(5), nullptr);
    EXPECT_TRUE(table.remove(9));
    EXPECT_TRUE(table.fdsBetween(0, 100).empty());
}

TEST(UringTest, CloseOfADescriptorThatIsNotARingIsNotDone) {
    EXPECT_EQ(uring_close(123456), CAPIO_TO_KERNEL);
}

namespace uring_test {

constexpr int CAPIO_FD = 901; // a descriptor number that nothing else of the tests uses

/// @brief A CAPIO file in the table of descriptors, for the length of a test
struct CapioFd {
    CapioFd() { fd_table->add(CAPIO_FD, "/capio/uring_test.dat", 0, 0, O_RDWR, false); }
    ~CapioFd() {
        if (fd_table->contains(CAPIO_FD)) {
            fd_table->remove(CAPIO_FD);
        }
    }
};

inline io_uring_sqe sqe_of(const uint8_t opcode, const int fd, const uint64_t user_data = 0) {
    io_uring_sqe sqe{};
    sqe.opcode    = opcode;
    sqe.fd        = fd;
    sqe.user_data = user_data;
    return sqe;
}

/// @brief Put @p sqes in the SQ of @p ring, as an application does, without submitting them
inline void queue(CapioRing &ring, const std::vector<io_uring_sqe> &sqes) {
    uint32_t tail = *ring.sq_tail;
    for (const io_uring_sqe &sqe : sqes) {
        const uint32_t slot = tail & *ring.sq_mask;
        ring.sqes[slot]     = sqe;
        if (!ring.no_sqarray) {
            ring.sq_array[slot] = slot;
        }
        ++tail;
    }
    __atomic_store_n(ring.sq_tail, tail, __ATOMIC_RELEASE);
}

/// @brief The CQEs in the CQ of @p ring, which the application consumes
inline std::vector<io_uring_cqe> reap(CapioRing &ring) {
    std::vector<io_uring_cqe> cqes;
    uint32_t head       = *ring.cq_head;
    const uint32_t tail = __atomic_load_n(ring.cq_tail, __ATOMIC_ACQUIRE);
    for (; head != tail; ++head) {
        cqes.push_back(ring.cqes[head & *ring.cq_mask]);
    }
    __atomic_store_n(ring.cq_head, head, __ATOMIC_RELEASE);
    return cqes;
}

/// @brief The result of the CQE with @p user_data in @p cqes, or INT32_MIN if there is none
inline int32_t res_of(const std::vector<io_uring_cqe> &cqes, const uint64_t user_data) {
    for (const io_uring_cqe &cqe : cqes) {
        if (cqe.user_data == user_data) {
            return cqe.res;
        }
    }
    return INT32_MIN;
}

/// @brief A ring set up as CAPIO sets it up (emulated, or @p passthrough: the kernel's)
inline std::shared_ptr<CapioRing> make_ring(int &fd, const bool passthrough,
                                            const unsigned flags = 0) {
    io_uring_params params{};
    params.flags         = flags;
    const CPResult_t res = capio_io_uring_setup(8, &params, 1, passthrough);
    fd                   = res.has_value() ? static_cast<int>(*res) : -1;
    return fd >= 0 ? ring_table().find(fd) : nullptr;
}

} // namespace uring_test

#define MAKE_RING_OR_SKIP(ring, fd, passthrough)                                                   \
    const auto ring = uring_test::make_ring(fd, passthrough);                                      \
    if (ring == nullptr) {                                                                         \
        GTEST_SKIP() << "io_uring is not available";                                               \
    }

TEST(UringTest, AReadOfACapioFileWaitsForTheBytesItReads) {
    uring_test::CapioFd capio;
    io_uring_sqe sqe = uring_test::sqe_of(IORING_OP_READ, uring_test::CAPIO_FD);
    sqe.off          = 100;
    sqe.len          = 20;
    UringFsPlan plan = uring_fs_plan(sqe);
    EXPECT_EQ(plan.action, UringFsAction::WAIT);
    EXPECT_EQ(plan.fd, uring_test::CAPIO_FD);
    EXPECT_EQ(plan.offset, 100);
    EXPECT_EQ(plan.count, 20);

    // -1 is the offset of the descriptor
    sqe.off = static_cast<uint64_t>(-1);
    EXPECT_EQ(uring_fs_plan(sqe).offset, -1);

    sqe.opcode = IORING_OP_READ_FIXED;
    EXPECT_EQ(uring_fs_plan(sqe).action, UringFsAction::WAIT);
}

TEST(UringTest, AVectoredReadWaitsForTheBytesOfAllItsBuffers) {
    uring_test::CapioFd capio;
    iovec iov[3]           = {{nullptr, 4}, {nullptr, 0}, {nullptr, 6}};
    io_uring_sqe sqe       = uring_test::sqe_of(IORING_OP_READV, uring_test::CAPIO_FD);
    sqe.addr               = reinterpret_cast<uintptr_t>(iov);
    sqe.len                = 3;
    sqe.off                = 8;
    const UringFsPlan plan = uring_fs_plan(sqe);
    EXPECT_EQ(plan.action, UringFsAction::WAIT);
    EXPECT_EQ(plan.offset, 8);
    EXPECT_EQ(plan.count, 10);
}

TEST(UringTest, ASpliceOrATeeOfACapioFileWaitsForWhatItTakes) {
    uring_test::CapioFd capio;
    io_uring_sqe sqe  = uring_test::sqe_of(IORING_OP_SPLICE, -1);
    sqe.splice_fd_in  = uring_test::CAPIO_FD;
    sqe.splice_off_in = 40;
    sqe.len           = 5;
    UringFsPlan plan  = uring_fs_plan(sqe);
    EXPECT_EQ(plan.action, UringFsAction::WAIT);
    EXPECT_EQ(plan.fd, uring_test::CAPIO_FD);
    EXPECT_EQ(plan.offset, 40);
    EXPECT_EQ(plan.count, 5);

    sqe.opcode = IORING_OP_TEE;
    EXPECT_EQ(uring_fs_plan(sqe).offset, -1);

    // Out to a CAPIO file: a write, which waits for nothing
    sqe.opcode       = IORING_OP_SPLICE;
    sqe.fd           = uring_test::CAPIO_FD;
    sqe.splice_fd_in = -1;
    EXPECT_EQ(uring_fs_plan(sqe).action, UringFsAction::PASS);
}

TEST(UringTest, AWriteOfACapioFileGoesToTheKernelAsItIs) {
    uring_test::CapioFd capio;
    for (const uint8_t opcode : {IORING_OP_NOP, IORING_OP_WRITE, IORING_OP_WRITE_FIXED,
                                 IORING_OP_WRITEV, IORING_OP_FSYNC, IORING_OP_STATX}) {
        EXPECT_EQ(uring_fs_plan(uring_test::sqe_of(opcode, uring_test::CAPIO_FD)).action,
                  UringFsAction::PASS)
            << "opcode " << static_cast<int>(opcode);
    }
}

TEST(UringTest, WhatTheServerMustHearOfIsNotImplementedInTheFsVariant) {
    uring_test::CapioFd capio;
    for (const uint8_t opcode : {IORING_OP_CLOSE, IORING_OP_FADVISE, IORING_OP_OPENAT,
                                 IORING_OP_UNLINKAT, IORING_OP_MKDIRAT, IORING_OP_POLL_ADD}) {
        EXPECT_EQ(uring_fs_plan(uring_test::sqe_of(opcode, uring_test::CAPIO_FD)).action,
                  UringFsAction::UNIMPLEMENTED)
            << "opcode " << static_cast<int>(opcode);
    }
}

TEST(UringTest, WhatIsNotOfCapioGoesToTheKernelAsItIs) {
    uring_test::CapioFd capio;
    // Another descriptor
    EXPECT_EQ(uring_fs_plan(uring_test::sqe_of(IORING_OP_READ, uring_test::CAPIO_FD + 1)).action,
              UringFsAction::PASS);
    EXPECT_EQ(uring_fs_plan(uring_test::sqe_of(IORING_OP_CLOSE, uring_test::CAPIO_FD + 1)).action,
              UringFsAction::PASS);
    // A registered file is never a CAPIO file
    io_uring_sqe fixed = uring_test::sqe_of(IORING_OP_CLOSE, uring_test::CAPIO_FD);
    fixed.flags        = IOSQE_FIXED_FILE;
    EXPECT_EQ(uring_fs_plan(fixed).action, UringFsAction::PASS);
}

TEST(UringTest, APassthroughRingIsTheKernelRingOfTheApplication) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, true)
    EXPECT_TRUE(ring->passthrough);
    EXPECT_EQ(ring->kernel.fd, fd);
    EXPECT_FALSE(ring->kernel.owns_fd);
    EXPECT_GE(ring->kernel.sq_entries, 8u);

    // enter goes to the kernel, which has the SQEs of the ring it was given
    uring_test::queue(*ring, {uring_test::sqe_of(IORING_OP_NOP, -1, 7)});
    EXPECT_EQ(capio_io_uring_enter(fd, 1, 1, IORING_ENTER_GETEVENTS, UringWaitArg{}, 1),
              CAPIO_TO_KERNEL);
    EXPECT_EQ(syscall(SYS_io_uring_enter, fd, 1, 1, IORING_ENTER_GETEVENTS, nullptr, 0), 1);
    const auto cqes = uring_test::reap(*ring);
    ASSERT_EQ(cqes.size(), 1u);
    EXPECT_EQ(cqes[0].user_data, 7u);

    // The close of the ring is the one of the kernel: the application's descriptor is closed once
    EXPECT_EQ(uring_close(fd), 0);
    EXPECT_EQ(ring_table().find(fd), nullptr);
    EXPECT_EQ(close(fd), -1);
    EXPECT_EQ(errno, EBADF);
}

TEST(UringTest, APassthroughRingRefusesWhatItCannotWatch) {
    io_uring_params params{};
    params.flags = IORING_SETUP_SQPOLL;
    EXPECT_EQ(capio_io_uring_setup(4, &params, 1, true), -EINVAL);
    params.flags = IORING_SETUP_SQE128;
    EXPECT_EQ(capio_io_uring_setup(4, &params, 1, true), -EINVAL);
    // The kernel answers for what is not CAPIO's
    EXPECT_EQ(capio_io_uring_setup(4, nullptr, 1, true), CAPIO_TO_KERNEL);
    params.flags = 0;
    EXPECT_EQ(capio_io_uring_setup(0, &params, 1, true), -EINVAL);
}

TEST(UringTest, APassthroughRingThatSubmitsWhatIsNotImplementedThrows) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, true)
    uring_test::CapioFd capio;
    uring_test::queue(*ring, {uring_test::sqe_of(IORING_OP_NOP, -1, 1),
                              uring_test::sqe_of(IORING_OP_CLOSE, uring_test::CAPIO_FD, 2)});
    // The NOP alone is fine
    EXPECT_NO_THROW(uring_fs_gate(*ring, 1, 1));
    EXPECT_THROW(uring_fs_gate(*ring, 2, 1), CapioUnimplementedException);
    EXPECT_THROW(capio_io_uring_enter(fd, 2, 0, 0, UringWaitArg{}, 1), CapioUnimplementedException);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, APassthroughRingWithoutAnSqArrayIsReadInOrder) {
    int fd          = -1;
    const auto ring = uring_test::make_ring(fd, true, IORING_SETUP_NO_SQARRAY);
    if (ring == nullptr) {
        GTEST_SKIP() << "io_uring with NO_SQARRAY is not available";
    }
    uring_test::CapioFd capio;
    uring_test::queue(*ring, {uring_test::sqe_of(IORING_OP_NOP, -1, 1),
                              uring_test::sqe_of(IORING_OP_FADVISE, uring_test::CAPIO_FD, 2)});
    EXPECT_THROW(uring_fs_gate(*ring, 2, 1), CapioUnimplementedException);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, ARegistrationOnAPassthroughRingGoesToTheKernel) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, true)
    uring_test::CapioFd capio;
    // CAPIO files cannot be registered, and the ring cannot be registered in itself
    int capio_fd = uring_test::CAPIO_FD;
    EXPECT_THROW(capio_io_uring_register(fd, IORING_REGISTER_FILES, &capio_fd, 1, 1),
                 CapioUnimplementedException);
    EXPECT_EQ(capio_io_uring_register(fd, IORING_REGISTER_RING_FDS, nullptr, 0, 1), -EOPNOTSUPP);
    // Another file is the kernel's
    int other = open("/dev/null", O_RDONLY);
    ASSERT_GE(other, 0);
    EXPECT_EQ(capio_io_uring_register(fd, IORING_REGISTER_FILES, &other, 1, 1), 0);
    EXPECT_EQ(capio_io_uring_register(fd, IORING_UNREGISTER_FILES, nullptr, 0, 1), 0);
    close(other);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, TheSqesOfAKernelRingThatCannotTakeThemCompleteWithAnError) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    KernelRing &k = ring->kernel;
    // Two SQEs in the SQ of the kernel ring, which the kernel has not taken
    uring_kernel_queue(*ring, uring_test::sqe_of(IORING_OP_NOP, -1, 11));
    uring_kernel_queue(*ring, uring_test::sqe_of(IORING_OP_NOP, -1, 12));
    EXPECT_EQ(k.pending, 2u);
    EXPECT_EQ(k.inflight, 2u);

    uring_kernel_fail_pending(*ring, -EAGAIN);
    EXPECT_EQ(k.pending, 0u);
    EXPECT_EQ(k.inflight, 0u);
    EXPECT_EQ(*k.sq_tail, *k.sq_head);
    const auto cqes = uring_test::reap(*ring);
    ASSERT_EQ(cqes.size(), 2u);
    EXPECT_EQ(uring_test::res_of(cqes, 11), -EAGAIN);
    EXPECT_EQ(uring_test::res_of(cqes, 12), -EAGAIN);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, TheWakeUpNopsOfCapioNeverReachTheApplication) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    io_uring_sqe wake = uring_test::sqe_of(IORING_OP_NOP, -1, CAPIO_URING_WAKE_USER_DATA);
    uring_kernel_queue(*ring, wake);
    uring_kernel_queue(*ring, uring_test::sqe_of(IORING_OP_NOP, -1, 5));
    uring_kernel_fail_pending(*ring, -EIO);
    const auto cqes = uring_test::reap(*ring);
    ASSERT_EQ(cqes.size(), 1u);
    EXPECT_EQ(cqes[0].user_data, 5u);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, ASqeForTheKernelIsServedByItsRingAndItsCqeComesBack) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    uring_test::queue(*ring, {uring_test::sqe_of(IORING_OP_NOP, -1, 21)});
    EXPECT_EQ(capio_io_uring_enter(fd, 1, 1, IORING_ENTER_GETEVENTS, UringWaitArg{}, 1), 1);
    const auto cqes = uring_test::reap(*ring);
    ASSERT_EQ(cqes.size(), 1u);
    EXPECT_EQ(cqes[0].user_data, 21u);
    EXPECT_EQ(cqes[0].res, 0);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, ASqeForCapioIsServedInPlaceAndInOrderWithTheOthers) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    uring_test::CapioFd capio;
    uring_test::queue(*ring, {uring_test::sqe_of(IORING_OP_FSYNC, uring_test::CAPIO_FD, 31),
                              uring_test::sqe_of(IORING_OP_NOP, -1, 33)});
    EXPECT_EQ(capio_io_uring_enter(fd, 2, 2, IORING_ENTER_GETEVENTS, UringWaitArg{}, 1), 2);
    const auto cqes = uring_test::reap(*ring);
    EXPECT_EQ(uring_test::res_of(cqes, 31), 0);
    EXPECT_EQ(uring_test::res_of(cqes, 33), 0);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, AChainOfCapioAndOtherFilesIsNotImplemented) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    uring_test::CapioFd capio;
    io_uring_sqe first = uring_test::sqe_of(IORING_OP_FSYNC, uring_test::CAPIO_FD, 51);
    first.flags        = IOSQE_IO_LINK;
    uring_test::queue(*ring, {first, uring_test::sqe_of(IORING_OP_FSYNC, 0, 52)});
    EXPECT_THROW(capio_io_uring_enter(fd, 2, 0, 0, UringWaitArg{}, 1), CapioUnimplementedException);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, AnEnterWithFlagsItDoesNotKnowIsRefused) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    EXPECT_EQ(capio_io_uring_enter(fd, 0, 0, 0x80000000u, UringWaitArg{}, 1), -EINVAL);
    EXPECT_EQ(capio_io_uring_enter(123456, 0, 0, 0, UringWaitArg{}, 1), CAPIO_TO_KERNEL);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, TheEventfdOfARingIsKeptAndForgotten) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    const int event = static_cast<int>(syscall(SYS_eventfd2, 0, 0));
    ASSERT_GE(event, 0);
    EXPECT_EQ(capio_io_uring_register(fd, IORING_REGISTER_EVENTFD, const_cast<int *>(&event), 1, 1),
              0);
    EXPECT_EQ(ring->eventfd, event);
    EXPECT_EQ(capio_io_uring_register(fd, IORING_UNREGISTER_EVENTFD, nullptr, 0, 1), 0);
    EXPECT_EQ(ring->eventfd, -1);
    // The ring cannot be registered: the application would call enter with a number CAPIO lacks
    EXPECT_EQ(capio_io_uring_register(fd, IORING_REGISTER_RING_FDS, nullptr, 0, 1), -EOPNOTSUPP);
    EXPECT_EQ(capio_io_uring_register(fd, IORING_UNREGISTER_RING_FDS, nullptr, 0, 1), -EOPNOTSUPP);
    EXPECT_EQ(capio_io_uring_register(654321, IORING_REGISTER_EVENTFD, nullptr, 0, 1),
              CAPIO_TO_KERNEL);
    close(event);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, TheKernelValidatesTheSizesOfARing) {
    int fd = -1;
    MAKE_RING_OR_SKIP(probe, fd, false)
    EXPECT_EQ(uring_close(fd), 0);

    io_uring_params params{};
    EXPECT_EQ(capio_io_uring_setup(0, &params, 1, false), -EINVAL);

    // Rounded to a power of two, and the CQ twice the SQ
    const CPResult_t rounded = capio_io_uring_setup(5, &params, 1, false);
    ASSERT_TRUE(rounded.has_value());
    EXPECT_EQ(params.sq_entries, 8u);
    EXPECT_EQ(params.cq_entries, 16u);
    EXPECT_EQ(uring_close(static_cast<int>(*rounded)), 0);

    // The size of the CQ is asked for
    params                 = {};
    params.flags           = IORING_SETUP_CQSIZE;
    params.cq_entries      = 30;
    const CPResult_t sized = capio_io_uring_setup(4, &params, 1, false);
    ASSERT_TRUE(sized.has_value());
    EXPECT_EQ(params.sq_entries, 4u);
    EXPECT_EQ(params.cq_entries, 32u);
    const auto ring = ring_table().find(static_cast<int>(*sized));
    ASSERT_NE(ring, nullptr);
    EXPECT_EQ(ring->cq_entries, 32u);
    EXPECT_EQ(*ring->cq_ring_entries, 32u);
    EXPECT_EQ(uring_close(static_cast<int>(*sized)), 0);

    // A CQ smaller than the SQ, and a size past the limit without CLAMP, are refused
    params            = {};
    params.flags      = IORING_SETUP_CQSIZE;
    params.cq_entries = 2;
    EXPECT_EQ(capio_io_uring_setup(4, &params, 1, false), -EINVAL);
    params = {};
    EXPECT_EQ(capio_io_uring_setup(1u << 20, &params, 1, false), -EINVAL);
    params.flags             = IORING_SETUP_CLAMP;
    const CPResult_t clamped = capio_io_uring_setup(1u << 20, &params, 1, false);
    ASSERT_TRUE(clamped.has_value());
    EXPECT_EQ(params.sq_entries, 32768u);
    EXPECT_EQ(uring_close(static_cast<int>(*clamped)), 0);
}

TEST(UringTest, ACqeThatDoesNotFitIsCountedAndTheOnesOfTheKernelWait) {
    io_uring_params params{};
    params.flags         = IORING_SETUP_CQSIZE;
    params.cq_entries    = 2;
    const CPResult_t res = capio_io_uring_setup(2, &params, 1, false);
    if (!res.has_value() || *res < 0) {
        GTEST_SKIP() << "io_uring is not available";
    }
    const int fd    = static_cast<int>(*res);
    const auto ring = ring_table().find(fd);
    ASSERT_NE(ring, nullptr);

    for (uint64_t user_data = 1; user_data <= 3; ++user_data) {
        uring_post_cqe(*ring, user_data, static_cast<int32_t>(user_data));
    }
    EXPECT_EQ(uring_cq_ready(*ring), 2u);
    EXPECT_FALSE(uring_cq_has_space(*ring));
    EXPECT_EQ(*ring->cq_overflow, 1u); // the third is dropped and counted

    // A CQE of the kernel stays in the CQ of the kernel while the CQ of the application is full
    KernelRing &k = ring->kernel;
    uring_kernel_queue(*ring, uring_test::sqe_of(IORING_OP_NOP, -1, 99));
    uring_kernel_flush(*ring);
    syscall(SYS_io_uring_enter, k.fd, 0, 1, IORING_ENTER_GETEVENTS, nullptr, 0);
    uring_collect(*ring);
    EXPECT_NE(*k.cq_head, __atomic_load_n(k.cq_tail, __ATOMIC_ACQUIRE));
    EXPECT_EQ(uring_cq_ready(*ring), 2u);
    EXPECT_EQ(*ring->sq_flags & IORING_SQ_CQ_OVERFLOW, IORING_SQ_CQ_OVERFLOW);

    // The application consumes one: the CQE of the kernel comes after the others
    EXPECT_EQ(ring->cqes[*ring->cq_head & *ring->cq_mask].user_data, 1u);
    __atomic_store_n(ring->cq_head, *ring->cq_head + 1, __ATOMIC_RELEASE);
    uring_collect(*ring);
    EXPECT_EQ(*k.cq_head, __atomic_load_n(k.cq_tail, __ATOMIC_ACQUIRE));
    EXPECT_EQ(ring->cqes[(*ring->cq_tail - 1) & *ring->cq_mask].user_data, 99u);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, AChainOfTheKernelIsTheKernels) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    io_uring_sqe first = uring_test::sqe_of(IORING_OP_NOP, -1, 61);
    first.flags        = IOSQE_IO_LINK;
    io_uring_sqe last  = uring_test::sqe_of(IORING_OP_NOP, -1, 63);
    last.flags         = IOSQE_IO_DRAIN;
    uring_test::queue(*ring, {first, uring_test::sqe_of(IORING_OP_NOP, -1, 62), last});
    EXPECT_EQ(capio_io_uring_enter(fd, 3, 3, IORING_ENTER_GETEVENTS, UringWaitArg{}, 1), 3);
    const auto cqes = uring_test::reap(*ring);
    EXPECT_EQ(uring_test::res_of(cqes, 61), 0);
    EXPECT_EQ(uring_test::res_of(cqes, 62), 0);
    EXPECT_EQ(uring_test::res_of(cqes, 63), 0);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, AChainThatReachesCapioIsNotImplemented) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    uring_test::CapioFd capio;
    // A kernel SQE linked to a CAPIO one
    io_uring_sqe nop = uring_test::sqe_of(IORING_OP_NOP, -1, 71);
    nop.flags        = IOSQE_IO_LINK;
    uring_test::queue(*ring, {nop, uring_test::sqe_of(IORING_OP_FSYNC, uring_test::CAPIO_FD, 72)});
    EXPECT_THROW(capio_io_uring_enter(fd, 2, 0, 0, UringWaitArg{}, 1), CapioUnimplementedException);
    EXPECT_EQ(uring_close(fd), 0);
}

TEST(UringTest, WhatNeedsAChainOrADrainOrASkippedCqeIsNotServedOnACapioFile) {
    int fd = -1;
    MAKE_RING_OR_SKIP(ring, fd, false)
    uring_test::CapioFd capio;
    for (const uint8_t flag : {IOSQE_IO_LINK, IOSQE_IO_HARDLINK, IOSQE_IO_DRAIN,
                               IOSQE_CQE_SKIP_SUCCESS, IOSQE_BUFFER_SELECT}) {
        io_uring_sqe sqe = uring_test::sqe_of(IORING_OP_FSYNC, uring_test::CAPIO_FD, 81);
        sqe.flags        = flag;
        int32_t res      = 0;
        EXPECT_THROW(uring_capio_exec(&sqe, 1, res), CapioUnimplementedException)
            << "SQE flag " << static_cast<int>(flag);
    }
    // IOSQE_ASYNC changes nothing for an SQE that is served in place
    io_uring_sqe async = uring_test::sqe_of(IORING_OP_FSYNC, uring_test::CAPIO_FD, 82);
    async.flags        = IOSQE_ASYNC;
    int32_t res        = -1;
    EXPECT_TRUE(uring_capio_exec(&async, 1, res));
    EXPECT_EQ(res, 0);
    EXPECT_EQ(uring_close(fd), 0);
}

#endif // SYS_io_uring_setup
#endif // CAPIO_TEST_UNIT_POSIX_URING_HPP
