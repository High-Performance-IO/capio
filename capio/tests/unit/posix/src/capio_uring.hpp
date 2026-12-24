#ifndef CAPIO_TEST_UNIT_POSIX_CAPIO_URING_HPP
#define CAPIO_TEST_UNIT_POSIX_CAPIO_URING_HPP

#include "common/constants.hpp"

#ifdef CAPIO_HAS_IO_URING
#include <gtest/gtest.h>

#include <algorithm>
#include <cerrno>
#include <vector>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "handlers/capio_descriptor.hpp"
#include "handlers/capio_uring.hpp"

#include "capio_process.hpp" // CapioProcessTest: a CAPIO file open on open_fd, the requests it sends

/*
 * The ring of the kernel, with the SQEs that CAPIO runs in place. There is no server: the SQEs
 * that need one (read, write) are in the system call tests. The tests are skipped where the kernel
 * refuses io_uring, e.g. in a container with the default seccomp profile.
 */
class UringTest : public CapioProcessTest, protected CapioUring {
  protected:
    int ring_fd = -1;
    io_uring_params params{};
    char *sq_ring      = nullptr;
    char *cq_ring      = nullptr;
    io_uring_sqe *sqes = nullptr;
    size_t sq_size = 0, cq_size = 0, sqes_size = 0;
    unsigned queued = 0;

    /// The ring as the application sees it: it maps the memory of the kernel
    bool openRing(const unsigned flags = 0) {
        params               = io_uring_params{};
        params.flags         = flags;
        const CPResult_t res = ioUringSetup(8, &params);
        if (!res.has_value() || *res < 0) {
            return false;
        }
        ring_fd           = static_cast<int>(*res);
        sq_size           = params.sq_off.array + params.sq_entries * sizeof(unsigned);
        cq_size           = params.cq_off.cqes + params.cq_entries * sizeof(io_uring_cqe);
        sqes_size         = params.sq_entries * sizeof(io_uring_sqe);
        const bool single = params.features & IORING_FEAT_SINGLE_MMAP;
        if (single) {
            sq_size = cq_size = std::max(sq_size, cq_size);
        }
        auto map = [this](const size_t size, const unsigned long long offset) {
            return mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, ring_fd,
                        static_cast<off_t>(offset));
        };
        sq_ring = static_cast<char *>(map(sq_size, IORING_OFF_SQ_RING));
        cq_ring = single ? sq_ring : static_cast<char *>(map(cq_size, IORING_OFF_CQ_RING));
        sqes    = static_cast<io_uring_sqe *>(map(sqes_size, IORING_OFF_SQES));
        return sq_ring != MAP_FAILED && cq_ring != MAP_FAILED && sqes != MAP_FAILED;
    }

    void TearDown() override {
        if (sqes != nullptr && sqes != MAP_FAILED) {
            munmap(sqes, sqes_size);
        }
        if (cq_ring != nullptr && cq_ring != sq_ring) {
            munmap(cq_ring, cq_size);
        }
        if (sq_ring != nullptr) {
            munmap(sq_ring, sq_size);
        }
        sqes    = nullptr;
        cq_ring = sq_ring = nullptr;
        if (ring_fd >= 0) {
            fd_table->remove(ring_fd);
            close(ring_fd);
            ring_fd = -1;
        }
        CapioProcessTest::TearDown();
    }

    /// Queue an SQE, as the application does
    void push(const io_uring_sqe &sqe) {
        auto *tail           = reinterpret_cast<unsigned *>(sq_ring + params.sq_off.tail);
        const unsigned mask  = *reinterpret_cast<unsigned *>(sq_ring + params.sq_off.ring_mask);
        const unsigned index = *tail & mask;
        sqes[index]          = sqe;
        reinterpret_cast<unsigned *>(sq_ring + params.sq_off.array)[index] = index;
        __atomic_store_n(tail, *tail + 1, __ATOMIC_RELEASE);
        ++queued;
    }

    /// io_uring_enter as the hook sees it: CAPIO's answer, or the kernel's if CAPIO leaves it
    long enter(const unsigned wait = 0) {
        const unsigned flags = wait > 0 ? IORING_ENTER_GETEVENTS : 0;
        const CPResult_t res = ioUringEnter(ring_fd, queued, wait, flags, 0, 0);
        const long submitted =
            res.has_value() ? *res
                            : syscall(SYS_io_uring_enter, ring_fd, queued, wait, flags, 0, 0);
        queued = 0;
        return submitted;
    }

    /// The CQEs in the CQ, consumed
    std::vector<io_uring_cqe> reap() {
        std::vector<io_uring_cqe> cqes;
        auto *head          = reinterpret_cast<unsigned *>(cq_ring + params.cq_off.head);
        const unsigned tail = __atomic_load_n(
            reinterpret_cast<unsigned *>(cq_ring + params.cq_off.tail), __ATOMIC_ACQUIRE);
        const unsigned mask = *reinterpret_cast<unsigned *>(cq_ring + params.cq_off.ring_mask);
        for (unsigned i = *head; i != tail; ++i) {
            cqes.push_back(
                reinterpret_cast<io_uring_cqe *>(cq_ring + params.cq_off.cqes)[i & mask]);
        }
        __atomic_store_n(head, tail, __ATOMIC_RELEASE);
        return cqes;
    }

    static io_uring_sqe sqeOf(const __u8 opcode, const int fd, const __u64 user_data) {
        io_uring_sqe sqe{};
        sqe.opcode    = opcode;
        sqe.fd        = fd;
        sqe.user_data = user_data;
        return sqe;
    }

    /**
     * Whether the test cannot run: no io_uring here, or no MSG_RING to deliver a result. Not a skip
     * of its own: GTEST_SKIP in a function returns from that function only, so the test does it.
     *
     * @return why it cannot run, or nullptr if the ring is open
     */
    const char *withoutMsgRing() {
        if (!openRing()) {
            return "io_uring is not available here";
        }
        if (!findRing(ring_fd)->msgRing()) {
            return "the kernel has no IORING_OP_MSG_RING (before Linux 5.18)";
        }
        return nullptr;
    }
};

TEST_F(UringTest, ARingIsAnObjectOfTheTableThatIsNotAFile) {
    if (!openRing()) {
        GTEST_SKIP() << "io_uring is not available here";
    }
    const auto ring = findRing(ring_fd);
    ASSERT_NE(ring, nullptr);
    EXPECT_TRUE(fd_table->contains(ring_fd));
    EXPECT_FALSE(fd_table->isFile(ring_fd));
    EXPECT_EQ(ring->fd(), ring_fd);
    EXPECT_EQ(fd_table->flags(ring_fd), O_RDWR);
    EXPECT_TRUE(fd_table->cloexec(ring_fd));
    EXPECT_EQ(findRing(open_fd), nullptr);
    EXPECT_EQ(pendingRequests(), 0); // the server knows files only
}

TEST_F(UringTest, SetupRefusesWhatCapioCannotServe) {
    EXPECT_EQ(ioUringSetup(8, nullptr), CAPIO_TO_KERNEL); // the kernel gives EFAULT
    io_uring_params polled{};
    polled.flags = IORING_SETUP_SQPOLL; // a thread of the kernel takes the SQEs: not CAPIO
    EXPECT_EQ(ioUringSetup(8, &polled), -EINVAL);
    EXPECT_EQ(fd_table->fds(), std::vector<int>{open_fd});
}

TEST_F(UringTest, TheCopyOfARingIsARingThatSharesTheLock) {
    if (!openRing()) {
        GTEST_SKIP() << "io_uring is not available here";
    }
    const CPResult_t copy = CapioDescriptor::dup(ring_fd);
    ASSERT_TRUE(copy.has_value());
    ASSERT_GT(*copy, 0);
    const auto first  = findRing(ring_fd);
    const auto second = findRing(static_cast<int>(*copy));
    ASSERT_NE(second, nullptr);
    EXPECT_NE(first, second);
    EXPECT_EQ(second->fd(), static_cast<int>(*copy));
    EXPECT_EQ(&first->lock(), &second->lock());
    EXPECT_EQ(pendingRequests(), 0); // not told to the server

    // The ring is the kernel's: closing a copy leaves the other usable
    fd_table->remove(static_cast<int>(*copy));
    close(static_cast<int>(*copy));
    EXPECT_NE(fcntl(ring_fd, F_GETFD), -1);
}

TEST_F(UringTest, AfterAForkTheLockIsNewAndFree) {
    if (!openRing()) {
        GTEST_SKIP() << "io_uring is not available here";
    }
    const auto ring = findRing(ring_fd);
    ring->lock().lock(); // held by a thread that is not in the child
    ring->afterFork();
    EXPECT_TRUE(ring->lock().try_lock());
    ring->lock().unlock();
}

TEST_F(UringTest, TheKernelDeliversTheResultOfAnSqeOfACapioFile) {
    if (const char *reason = withoutMsgRing()) {
        GTEST_SKIP() << reason;
    }
    push(sqeOf(IORING_OP_FSYNC, open_fd, 77));
    push(sqeOf(IORING_OP_NOP, -1, 78)); // the kernel's, in the same call
    EXPECT_EQ(enter(2), 2);

    // One CQE for each, with the user_data of the application, and none of the delivery
    const auto cqes = reap();
    ASSERT_EQ(cqes.size(), 2U);
    for (const auto &cqe : cqes) {
        EXPECT_EQ(cqe.res, 0);
    }
    EXPECT_EQ(
        std::count_if(cqes.begin(), cqes.end(), [](const auto &c) { return c.user_data == 77; }),
        1);
    EXPECT_EQ(
        std::count_if(cqes.begin(), cqes.end(), [](const auto &c) { return c.user_data == 78; }),
        1);
}

TEST_F(UringTest, AnSqeOfAnotherFileGoesToTheKernel) {
    if (const char *reason = withoutMsgRing()) {
        GTEST_SKIP() << reason;
    }
    const int zero = open("/dev/zero", O_RDONLY);
    ASSERT_NE(zero, -1);
    char buffer[4]    = {1, 1, 1, 1};
    io_uring_sqe read = sqeOf(IORING_OP_READ, zero, 5);
    read.addr         = reinterpret_cast<uintptr_t>(buffer);
    read.len          = sizeof(buffer);
    push(read);
    EXPECT_EQ(enter(1), 1);
    const auto cqes = reap();
    ASSERT_EQ(cqes.size(), 1U);
    EXPECT_EQ(cqes[0].res, 4); // the kernel read it: CAPIO did not
    EXPECT_EQ(buffer[0], 0);
    close(zero);
}

TEST_F(UringTest, AnSqeThatClosesACapioFileClosesIt) {
    if (const char *reason = withoutMsgRing()) {
        GTEST_SKIP() << reason;
    }
    const int other = open("/dev/null", O_WRONLY);
    ASSERT_NE(other, -1);
    fd_table->add(other, "/capio/closed", 0, 0, O_WRONLY, false);
    push(sqeOf(IORING_OP_CLOSE, other, 9));
    EXPECT_EQ(enter(1), 1);

    const auto cqes = reap();
    ASSERT_EQ(cqes.size(), 1U);
    EXPECT_EQ(cqes[0].user_data, 9U);
    EXPECT_EQ(cqes[0].res, 0);
    EXPECT_FALSE(fd_table->contains(other));
    EXPECT_EQ(fcntl(other, F_GETFD), -1); // closed for the kernel too
    EXPECT_EQ(nextRequest(), closeRequest(requests_tid, other));
}

TEST_F(UringTest, WhatCapioDoesNotImplementOnACapioFileThrows) {
    if (const char *reason = withoutMsgRing()) {
        GTEST_SKIP() << reason;
    }
    // An opcode it does not serve
    push(sqeOf(IORING_OP_FADVISE, open_fd, 1));
    EXPECT_THROW(enter(1), CapioUnimplementedException);
    queued = 0;

    // A flag it cannot honour: the SQE runs now, not after another
    io_uring_sqe linked = sqeOf(IORING_OP_FSYNC, open_fd, 2);
    linked.flags        = IOSQE_IO_LINK;
    push(linked);
    EXPECT_THROW(enter(1), CapioUnimplementedException);
    queued = 0;

    // A chain that reaches a CAPIO file
    io_uring_sqe first = sqeOf(IORING_OP_NOP, -1, 3);
    first.flags        = IOSQE_IO_LINK;
    push(first);
    push(sqeOf(IORING_OP_FSYNC, open_fd, 4));
    EXPECT_THROW(enter(2), CapioUnimplementedException);
    queued = 0;
}

TEST_F(UringTest, RegisteringFilesOrTheRingIsRefused) {
    if (!openRing()) {
        GTEST_SKIP() << "io_uring is not available here";
    }
    for (const unsigned opcode :
         {IORING_REGISTER_FILES, IORING_REGISTER_FILES_UPDATE, IORING_REGISTER_FILES2,
          IORING_REGISTER_FILES_UPDATE2, IORING_REGISTER_RING_FDS, IORING_UNREGISTER_RING_FDS}) {
        EXPECT_EQ(ioUringRegister(ring_fd, opcode), -EOPNOTSUPP) << "opcode " << opcode;
    }
    // IORING_REGISTER_USE_REGISTERED_RING: the number is an index of registered rings, not ours
    constexpr unsigned USE_REGISTERED_RING = 1U << 31;
    // The rest is the kernel's, and what is not a ring is not CAPIO's to refuse
    EXPECT_EQ(ioUringRegister(ring_fd, IORING_REGISTER_PROBE), CAPIO_TO_KERNEL);
    EXPECT_EQ(ioUringRegister(ring_fd, IORING_REGISTER_FILES | USE_REGISTERED_RING),
              CAPIO_TO_KERNEL);
    EXPECT_EQ(ioUringRegister(open_fd, IORING_REGISTER_FILES), CAPIO_TO_KERNEL);
}

TEST_F(UringTest, EnterLeavesToTheKernelWhatIsNotForCapio) {
    if (!openRing()) {
        GTEST_SKIP() << "io_uring is not available here";
    }
    EXPECT_EQ(ioUringEnter(open_fd, 1, 0, 0, 0, 0), CAPIO_TO_KERNEL); // not a ring
    EXPECT_EQ(ioUringEnter(ring_fd, 0, 1, IORING_ENTER_GETEVENTS, 0, 0),
              CAPIO_TO_KERNEL); // nothing to submit
    EXPECT_EQ(ioUringEnter(ring_fd, 1, 0, IORING_ENTER_REGISTERED_RING, 0, 0),
              CAPIO_TO_KERNEL); // an index, not a number
}

// IORING_SETUP_NO_SQARRAY is not in older kernel headers
#ifndef IORING_SETUP_NO_SQARRAY
#define IORING_SETUP_NO_SQARRAY (1U << 16)
#endif

/*
 * A ring laid out in plain memory, as the kernel would: the SQ and the SQEs are anonymous pages,
 * and the descriptor of the ring is /dev/null. No kernel ring is needed, so these tests run where
 * io_uring is refused too. What the kernel would take, io_uring_enter, fails here: the tests look
 * at what CAPIO did to the SQEs before that.
 */
class FakeRingTest : public CapioProcessTest, protected CapioUring {
  protected:
    static constexpr unsigned ENTRIES = 8;
    static constexpr unsigned HEAD = 0, TAIL = 4, MASK = 8, ARRAY = 64;

    int ring_fd = -1;
    io_uring_params params{};
    char *sq_ring      = nullptr;
    io_uring_sqe *sqes = nullptr;
    unsigned queued    = 0;
    std::shared_ptr<CapioRing> ring;

    static io_uring_params layout(const unsigned flags = 0) {
        io_uring_params layout{};
        layout.flags            = flags;
        layout.sq_entries       = ENTRIES;
        layout.sq_off.head      = HEAD;
        layout.sq_off.tail      = TAIL;
        layout.sq_off.ring_mask = MASK;
        layout.sq_off.array     = ARRAY;
        return layout;
    }

    /// Make the ring of the table, of memory that this fixture also sees
    void openRing(const bool msgRing = true, const unsigned flags = 0) {
        params = layout(flags);
        ring   = CapioRing::create(
            params, msgRing, [this](const size_t size, const unsigned long long offset) {
                void *memory =
                    mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
                if (memory == MAP_FAILED) {
                    return static_cast<void *>(nullptr);
                }
                (offset == IORING_OFF_SQ_RING ? sq_ring : reinterpret_cast<char *&>(sqes)) =
                    static_cast<char *>(memory);
                return memory;
            });
        ASSERT_NE(ring, nullptr);
        *reinterpret_cast<unsigned *>(sq_ring + MASK) = ENTRIES - 1;
        ring_fd                                       = open("/dev/null", O_RDWR);
        ASSERT_NE(ring_fd, -1);
        fd_table->addObject(ring_fd, ring, true);
    }

    /// Forget a descriptor of the table and close it
    void forget(const int fd) {
        fd_table->remove(fd);
        close(fd);
    }

    void TearDown() override {
        if (ring_fd >= 0) {
            fd_table->remove(ring_fd);
            close(ring_fd);
            ring_fd = -1;
        }
        ring.reset();
        CapioProcessTest::TearDown();
    }

    /// Queue an SQE, as the application does. @p index is the slot of the SQEs it takes
    void push(const io_uring_sqe &sqe, const unsigned index) {
        auto *tail  = reinterpret_cast<unsigned *>(sq_ring + TAIL);
        sqes[index] = sqe;
        reinterpret_cast<unsigned *>(sq_ring + ARRAY)[*tail & (ENTRIES - 1)] = index;
        __atomic_store_n(tail, *tail + 1, __ATOMIC_RELEASE);
        ++queued;
    }
    void push(const io_uring_sqe &sqe) { push(sqe, queued); }

    /// What io_uring_enter answers: the kernel's error here, for the descriptor is not a ring
    long enter(const unsigned flags = 0, const unsigned wait = 0) {
        const CPResult_t res = ioUringEnter(ring_fd, queued, wait, flags, 0, 0);
        queued               = 0;
        return res.has_value() ? *res : 0L;
    }

    /// Whether the SQE of this slot was made a message of the ring to itself
    bool isDelivery(const unsigned index, const __u64 user_data, const int32_t res) const {
        const io_uring_sqe &sqe = sqes[index];
        return sqe.opcode == IORING_OP_MSG_RING && sqe.fd == ring_fd && sqe.off == user_data &&
               sqe.len == static_cast<uint32_t>(res) && sqe.addr == IORING_MSG_DATA &&
               sqe.user_data == user_data && sqe.flags == IOSQE_CQE_SKIP_SUCCESS;
    }

    static io_uring_sqe sqeOf(const __u8 opcode, const int fd, const __u64 user_data) {
        io_uring_sqe sqe{};
        sqe.opcode    = opcode;
        sqe.fd        = fd;
        sqe.user_data = user_data;
        return sqe;
    }
};

TEST_F(FakeRingTest, TheSqeOfACapioFileBecomesAMessageThatCarriesItsResult) {
    openRing();
    push(sqeOf(IORING_OP_FSYNC, open_fd, 77));
    push(sqeOf(IORING_OP_NOP, -1, 78));
    EXPECT_LT(enter(), 0); // the kernel has no ring behind the descriptor

    EXPECT_TRUE(isDelivery(0, 77, 0));
    EXPECT_EQ(sqes[1].opcode, IORING_OP_NOP); // the kernel's: as the application made it
    EXPECT_EQ(sqes[1].user_data, 78U);
}

TEST_F(FakeRingTest, WhatIsNotAnSqeOfCapioIsLeftAsItIs) {
    openRing();
    const int other = open("/dev/null", O_RDONLY);
    ASSERT_NE(other, -1);
    io_uring_sqe fixed  = sqeOf(IORING_OP_FSYNC, open_fd, 1);
    fixed.flags         = IOSQE_FIXED_FILE; // an index of the ring: not a descriptor
    io_uring_sqe direct = sqeOf(IORING_OP_CLOSE, open_fd, 2);
    direct.file_index   = 1; // a direct descriptor
    push(fixed);
    push(sqeOf(IORING_OP_FSYNC, -1, 3));
    push(sqeOf(IORING_OP_FSYNC, ring_fd, 4)); // the ring is not a file
    push(direct);
    push(sqeOf(IORING_OP_READ, other, 5)); // a file of the kernel
    EXPECT_LT(enter(), 0);
    for (unsigned i = 0; i < 5; ++i) {
        EXPECT_NE(sqes[i].opcode, IORING_OP_MSG_RING) << "slot " << i;
    }
    close(other);
}

TEST_F(FakeRingTest, ASubmitOfLessSqesLeavesTheRestQueued) {
    openRing();
    push(sqeOf(IORING_OP_FSYNC, open_fd, 1));
    push(sqeOf(IORING_OP_FSYNC, open_fd, 2));
    const CPResult_t res = ioUringEnter(ring_fd, 1, 0, 0, 0, 0);
    EXPECT_LT(*res, 0);
    EXPECT_TRUE(isDelivery(0, 1, 0));
    EXPECT_EQ(sqes[1].opcode, IORING_OP_FSYNC); // not submitted: not run
}

TEST_F(FakeRingTest, AnSqeOutOfTheSqIsSkippedAsTheKernelDoesIt) {
    openRing();
    push(sqeOf(IORING_OP_FSYNC, open_fd, 1), ENTRIES); // an index the SQ does not have
    EXPECT_LT(enter(), 0);
    EXPECT_EQ(pendingRequests(), 0);
}

TEST_F(FakeRingTest, WithoutAnArrayTheSqesAreInTheOrderOfTheSq) {
    openRing(true, IORING_SETUP_NO_SQARRAY);
    auto *tail = reinterpret_cast<unsigned *>(sq_ring + TAIL);
    sqes[0]    = sqeOf(IORING_OP_FSYNC, open_fd, 5);
    __atomic_store_n(tail, 1, __ATOMIC_RELEASE);
    EXPECT_LT(*ioUringEnter(ring_fd, 1, 0, 0, 0, 0), 0);
    EXPECT_TRUE(isDelivery(0, 5, 0));
}

TEST_F(FakeRingTest, TheSqAndTheCqAreOneRegionOnAKernelThatSaysSo) {
    io_uring_params one = layout();
    one.features        = IORING_FEAT_SINGLE_MMAP;
    one.cq_entries      = 1024;
    size_t asked        = 0;
    const auto made =
        CapioRing::create(one, true, [&](const size_t size, const unsigned long long offset) {
            if (offset == IORING_OFF_SQ_RING) {
                asked = size;
            }
            return mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        });
    EXPECT_NE(made, nullptr);
    EXPECT_GE(asked, 1024 * sizeof(io_uring_cqe)); // the larger of the two
}

TEST_F(FakeRingTest, WithoutMemoryThereIsNoRing) {
    EXPECT_EQ(CapioRing::create(layout(), true,
                                [](const size_t, const unsigned long long) {
                                    return static_cast<void *>(nullptr);
                                }),
              nullptr);
    // The SQ is mapped and the SQEs are not: what was mapped is unmapped with the failure
    EXPECT_EQ(CapioRing::create(layout(), true,
                                [](const size_t size, const unsigned long long offset) {
                                    return offset == IORING_OFF_SQ_RING
                                               ? mmap(nullptr, size, PROT_READ | PROT_WRITE,
                                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0)
                                               : nullptr;
                                }),
              nullptr);
    // A ring of the kernel on a descriptor that is not one has nothing to map
    const int not_a_ring = open("/dev/null", O_RDWR);
    ASSERT_NE(not_a_ring, -1);
    EXPECT_EQ(CapioRing::create(not_a_ring, layout(), true), nullptr);
    close(not_a_ring);
}

TEST_F(FakeRingTest, TheDataOfAnSqeIsWrittenToTheCapioFile) {
    openRing();
    char data[4]       = "abc";
    io_uring_sqe write = sqeOf(IORING_OP_WRITE, open_fd, 1);
    write.addr         = reinterpret_cast<uintptr_t>(data);
    write.len          = 3;
    write.off          = static_cast<__u64>(-1); // at the offset of the descriptor
    io_uring_sqe fixed = write;                  // the same, from a registered buffer
    fixed.opcode       = IORING_OP_WRITE_FIXED;
    fixed.user_data    = 2;
    iovec iov{data, 2};
    io_uring_sqe vectored   = sqeOf(IORING_OP_WRITEV, open_fd, 3);
    vectored.addr           = reinterpret_cast<uintptr_t>(&iov);
    vectored.len            = 1;
    vectored.off            = 0; // at an offset: the one of the descriptor is back afterwards
    // A seek waits for the reply of the server, there is none here: the two seeks are answered
    constexpr off64_t reply = 0;
    TestClientRequests::responses().write(&reply);
    TestClientRequests::responses().write(&reply);
    push(write);
    push(fixed);
    push(vectored);
    EXPECT_LT(enter(), 0);
    EXPECT_TRUE(isDelivery(0, 1, 3));
    EXPECT_TRUE(isDelivery(1, 2, 3));
    EXPECT_TRUE(isDelivery(2, 3, 2));
    EXPECT_EQ(fd_table->offset(open_fd), 6); // 3 and 3, then 2 at 0, then back
}

TEST_F(FakeRingTest, AnOffsetThatCannotBeReachedIsTheErrorOfTheSqe) {
    openRing();
    io_uring_sqe write = sqeOf(IORING_OP_WRITE, open_fd, 1);
    write.off          = 1ULL << 63; // negative: not the offset of the descriptor, nor a position
    push(write);
    EXPECT_LT(enter(), 0);
    EXPECT_TRUE(isDelivery(0, 1, -EINVAL));
}

TEST_F(FakeRingTest, AReadOfNothingReadsNothing) {
    openRing();
    fd_table->setFlags(open_fd, O_RDONLY);
    iovec iov{nullptr, 0};
    io_uring_sqe vectored = sqeOf(IORING_OP_READV, open_fd, 3);
    vectored.addr         = reinterpret_cast<uintptr_t>(&iov);
    vectored.len          = 1;
    io_uring_sqe plain    = sqeOf(IORING_OP_READ, open_fd, 1);
    io_uring_sqe fixed    = sqeOf(IORING_OP_READ_FIXED, open_fd, 2);
    // At the offset of the descriptor: an offset is a seek, which waits for the server
    plain.off = fixed.off = vectored.off = static_cast<__u64>(-1);
    push(plain);
    push(fixed);
    push(vectored);
    EXPECT_LT(enter(), 0);
    for (unsigned i = 0; i < 3; ++i) {
        EXPECT_TRUE(isDelivery(i, i + 1, 0)) << "slot " << i;
    }
}

TEST_F(FakeRingTest, AnSqeThatClosesACapioFileClosesIt) {
    openRing();
    push(sqeOf(IORING_OP_CLOSE, open_fd, 9));
    EXPECT_LT(enter(), 0);
    EXPECT_TRUE(isDelivery(0, 9, 0));
    EXPECT_FALSE(fd_table->contains(open_fd));
    EXPECT_EQ(nextRequest(), closeRequest(requests_tid, open_fd));
}

TEST_F(FakeRingTest, WhatCapioDoesNotImplementOnACapioFileThrows) {
    openRing();
    push(sqeOf(IORING_OP_FADVISE, open_fd, 1));
    EXPECT_THROW(enter(), CapioUnimplementedException);

    io_uring_sqe linked = sqeOf(IORING_OP_FSYNC, open_fd, 2);
    linked.flags        = IOSQE_IO_LINK;
    push(linked);
    EXPECT_THROW(enter(), CapioUnimplementedException);

    io_uring_sqe first = sqeOf(IORING_OP_NOP, -1, 3);
    first.flags        = IOSQE_IO_LINK;
    push(first);
    push(sqeOf(IORING_OP_FSYNC, open_fd, 4));
    EXPECT_THROW(enter(), CapioUnimplementedException);
}

TEST_F(FakeRingTest, WithoutAWayToDeliverTheResultACapioFileThrows) {
    openRing(false); // a kernel before Linux 5.18
    push(sqeOf(IORING_OP_FSYNC, open_fd, 1));
    EXPECT_THROW(enter(), CapioUnimplementedException);
    TearDown();
    SetUp();
    openRing(true, IORING_SETUP_IOPOLL); // a ring that cannot receive it
    push(sqeOf(IORING_OP_FSYNC, open_fd, 1));
    EXPECT_THROW(enter(), CapioUnimplementedException);
}

TEST_F(FakeRingTest, TheKernelWaitsAfterTheSqesAreTakenAndWithoutTheLock) {
    openRing();
    push(sqeOf(IORING_OP_FSYNC, open_fd, 1));
    EXPECT_LT(enter(IORING_ENTER_GETEVENTS, 1), 0); // the submit failed: no wait
    EXPECT_TRUE(ring->lock().try_lock());           // and the lock is free
    ring->lock().unlock();
    EXPECT_EQ(enter(), 0L); // nothing queued any more
}

TEST_F(FakeRingTest, EnterLeavesToTheKernelWhatIsNotForCapio) {
    openRing();
    EXPECT_EQ(ioUringEnter(open_fd, 1, 0, 0, 0, 0), CAPIO_TO_KERNEL);
    EXPECT_EQ(ioUringEnter(ring_fd, 0, 1, IORING_ENTER_GETEVENTS, 0, 0), CAPIO_TO_KERNEL);
    EXPECT_EQ(ioUringEnter(ring_fd, 1, 0, IORING_ENTER_REGISTERED_RING, 0, 0), CAPIO_TO_KERNEL);
}

TEST_F(FakeRingTest, SetupGivesTheErrorOfTheKernel) {
    io_uring_params none{};
    const CPResult_t res = ioUringSetup(0, &none); // no entries: the kernel refuses
    ASSERT_TRUE(res.has_value());
    EXPECT_LT(*res, 0);
    EXPECT_EQ(fd_table->fds(), std::vector<int>{open_fd});
}

TEST_F(FakeRingTest, RegisteringFilesOrTheRingIsRefused) {
    openRing();
    for (const unsigned opcode :
         {IORING_REGISTER_FILES, IORING_REGISTER_FILES_UPDATE, IORING_REGISTER_FILES2,
          IORING_REGISTER_FILES_UPDATE2, IORING_REGISTER_RING_FDS, IORING_UNREGISTER_RING_FDS}) {
        EXPECT_EQ(ioUringRegister(ring_fd, opcode), -EOPNOTSUPP) << "opcode " << opcode;
    }
    constexpr unsigned USE_REGISTERED_RING = 1U << 31;
    EXPECT_EQ(ioUringRegister(ring_fd, IORING_REGISTER_PROBE), CAPIO_TO_KERNEL);
    EXPECT_EQ(ioUringRegister(ring_fd, IORING_REGISTER_FILES | USE_REGISTERED_RING),
              CAPIO_TO_KERNEL);
    EXPECT_EQ(ioUringRegister(open_fd, IORING_REGISTER_FILES), CAPIO_TO_KERNEL);
}

TEST_F(FakeRingTest, TheCopyOfARingSharesTheLockAndTheQueue) {
    openRing();
    const auto copy = ring->duplicate();
    ASSERT_NE(copy, nullptr);
    const auto copied = std::dynamic_pointer_cast<CapioRing>(copy);
    ASSERT_NE(copied, nullptr);
    EXPECT_NE(copied, ring);
    EXPECT_EQ(&copied->lock(), &ring->lock());
    EXPECT_EQ(copied->msgRing(), ring->msgRing());
    EXPECT_EQ(copied->polled(), ring->polled());
    EXPECT_EQ(copied->flags(), ring->flags());
    EXPECT_TRUE(copied->cloexec());

    ring->lock().lock(); // held by a thread that is not in the child
    ring->afterFork();
    EXPECT_TRUE(copied->lock().try_lock());
    copied->lock().unlock();
}

TEST_F(FakeRingTest, TheKernelTakesTheSqesThenTheCallWaitsForTheEvents) {
    openRing();
    push(sqeOf(IORING_OP_FSYNC, open_fd, 1));
    long taken = 0;
    {
        MockSyscalls kernel;
        kernel.results[SYS_io_uring_enter] = 1; // it took the SQE, and waited
        taken                              = enter(IORING_ENTER_GETEVENTS, 1);
    }
    EXPECT_EQ(taken, 1);
    EXPECT_TRUE(isDelivery(0, 1, 0));
    EXPECT_TRUE(ring->lock().try_lock());
    ring->lock().unlock();
}

TEST_F(FakeRingTest, WhenTheKernelTakesLessThanItWasGivenItDoesNotWait) {
    openRing();
    push(sqeOf(IORING_OP_FSYNC, open_fd, 1));
    MockSyscalls kernel;
    kernel.results[SYS_io_uring_enter] = 0;
    EXPECT_EQ(enter(IORING_ENTER_GETEVENTS, 1), 0);
}

TEST_F(FakeRingTest, WithoutEventsToWaitForTheAnswerIsTheOneOfTheKernel) {
    openRing();
    push(sqeOf(IORING_OP_FSYNC, open_fd, 1));
    MockSyscalls kernel;
    kernel.results[SYS_io_uring_enter] = 1;
    EXPECT_EQ(enter(), 1);
}

TEST_F(FakeRingTest, TheKernelProbesWhetherItHasMsgRing) {
    EXPECT_FALSE(hasMsgRing(open_fd)); // not a ring: the probe fails
    MockSyscalls kernel;
    kernel.results[SYS_io_uring_register] = 0; // a probe that lists no opcode
    EXPECT_FALSE(hasMsgRing(open_fd));
}

TEST_F(FakeRingTest, SetupMakesTheRingOfTheDescriptorTheKernelGave) {
    // A file as large as the offset of the SQEs stands for the ring
    char path[]      = "/tmp/capio_ring_XXXXXX";
    const int memory = mkstemp(path);
    ASSERT_NE(memory, -1);
    unlink(path);
    ASSERT_EQ(ftruncate(memory, static_cast<off_t>(IORING_OFF_SQES) + 4096), 0);
    {
        MockSyscalls kernel;
        kernel.results[SYS_io_uring_setup] = memory;
        io_uring_params made               = layout();
        const CPResult_t res               = ioUringSetup(ENTRIES, &made);
        ASSERT_TRUE(res.has_value());
        EXPECT_EQ(*res, memory);
        const auto setup = findRing(memory);
        ASSERT_NE(setup, nullptr);
        EXPECT_FALSE(setup->msgRing()); // the probe of a file fails
        EXPECT_TRUE(fd_table->cloexec(memory));
        fd_table->remove(memory);
    }
    close(memory);
}

TEST_F(FakeRingTest, ARingThatCannotBeMappedIsClosedAndSetupFails) {
    const int not_a_ring = open("/dev/null", O_RDWR);
    ASSERT_NE(not_a_ring, -1);
    {
        MockSyscalls kernel;
        kernel.results[SYS_io_uring_setup] = not_a_ring;
        io_uring_params made               = layout();
        EXPECT_EQ(ioUringSetup(ENTRIES, &made), -ENOMEM);
        EXPECT_EQ(kernel.closed, std::vector<int>{not_a_ring});
        EXPECT_FALSE(fd_table->contains(not_a_ring));
    }
    close(not_a_ring);
}

TEST_F(FakeRingTest, ACopyOfTheDescriptorOfARingIsARingToo) {
    openRing();
    const CPResult_t copy = CapioDescriptor::dup(ring_fd);
    ASSERT_TRUE(copy.has_value());
    const int fd = static_cast<int>(*copy);
    EXPECT_NE(findRing(fd), nullptr);
    EXPECT_EQ(pendingRequests(), 0); // the server knows files only
    forget(fd);

    const long min = CapioDescriptor::fcntlDupFd(ring_fd, 100, true);
    ASSERT_GE(min, 100);
    EXPECT_NE(findRing(static_cast<int>(min)), nullptr);
    EXPECT_TRUE(fd_table->cloexec(static_cast<int>(min)));
    forget(static_cast<int>(min));

    const CPResult_t by_fcntl = CapioDescriptor::fcntl(ring_fd, F_DUPFD, 100);
    ASSERT_TRUE(by_fcntl.has_value());
    EXPECT_NE(findRing(static_cast<int>(*by_fcntl)), nullptr);
    forget(static_cast<int>(*by_fcntl));
    EXPECT_EQ(pendingRequests(), 0);
}

TEST_F(FakeRingTest, AFileCopiedIsToldToTheServerARingIsNot) {
    openRing();
    const CPResult_t copy = CapioDescriptor::dup(open_fd);
    ASSERT_TRUE(copy.has_value());
    const int fd = static_cast<int>(*copy);
    EXPECT_TRUE(fd_table->isFile(fd));
    EXPECT_EQ(pendingRequests(), 1);
    forget(fd);

    const long again = CapioDescriptor::fcntlDupFd(open_fd, 100, false);
    ASSERT_GE(again, 100);
    EXPECT_TRUE(fd_table->isFile(static_cast<int>(again)));
    EXPECT_EQ(pendingRequests(), 2);
    forget(static_cast<int>(again));
}

TEST_F(FakeRingTest, ACopyThatTheKernelRefusesChangesNothing) {
    openRing();
    const std::vector<int> before = fd_table->fds();
    MockSyscalls kernel;
    kernel.results[SYS_dup] = -EMFILE;
    EXPECT_EQ(CapioDescriptor::dup(ring_fd), -EMFILE);
    EXPECT_EQ(fd_table->fds(), before);
}

TEST_F(FakeRingTest, ARingThatReplacesAFileClosesItForTheServer) {
    openRing();
    ASSERT_TRUE(CapioDescriptor::dupOnto(ring_fd, open_fd, 0, false).has_value());
    EXPECT_NE(findRing(open_fd), nullptr);
    EXPECT_FALSE(fd_table->isFile(open_fd));
    EXPECT_EQ(nextRequest(), closeRequest(requests_tid, open_fd)); // and no dup of a file
    EXPECT_EQ(pendingRequests(), 0);
}

TEST_F(FakeRingTest, AFileThatReplacesARingIsADupOfTheFile) {
    openRing();
    ASSERT_TRUE(CapioDescriptor::dupOnto(open_fd, ring_fd, 0, false).has_value());
    EXPECT_EQ(findRing(ring_fd), nullptr);
    EXPECT_TRUE(fd_table->isFile(ring_fd));
    EXPECT_EQ(fd_table->path(ring_fd), fd_table->path(open_fd));
    EXPECT_EQ(pendingRequests(), 1); // the dup of the file, and no close of a ring
}

TEST_F(FakeRingTest, TheAdapterGivesTheCallsToTheRing) {
    openRing();
    EXPECT_EQ(CapioSyscallAdapter::ioUringSetup(ENTRIES, 0, 0, 0, 0, 0), CAPIO_TO_KERNEL);
    EXPECT_EQ(CapioSyscallAdapter::ioUringEnter(open_fd, 1, 0, 0, 0, 0), CAPIO_TO_KERNEL);
    EXPECT_EQ(CapioSyscallAdapter::ioUringRegister(ring_fd, IORING_REGISTER_FILES, 0, 0, 0, 0),
              -EOPNOTSUPP);
}

#endif // CAPIO_HAS_IO_URING

#endif // CAPIO_TEST_UNIT_POSIX_CAPIO_URING_HPP
