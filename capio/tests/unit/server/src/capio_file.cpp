#include "common/constants.hpp"
#include "common/dirent.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "storage/file/file.hpp"
#include "storage/file/guard.hpp"
#include "storage/manager.hpp"

extern StorageManager *storage_manager;
extern Backend *backend;

#include <algorithm>
#include <atomic>
#include <future>
#include <gtest/gtest.h>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

TEST(ServerTest, TestInsertSingleSector) {
    CapioFile c_file;
    c_file.insertSector(1, 3);
    const auto sectors = c_file.getSectors();
    EXPECT_EQ(sectors.size(), 1);
    EXPECT_NE(std::find(sectors.begin(), sectors.end(), std::pair<off64_t, off64_t>{1L, 3L}),
              sectors.end());
}

TEST(ServerTest, TestBufferAllocation) {
    CapioFile c_file;
    EXPECT_TRUE(c_file.bufferToAllocate());
    EXPECT_FALSE(c_file.hasDirectoryEntry("entry"));
    c_file.createBuffer("test.dat", true);
    EXPECT_FALSE(c_file.bufferToAllocate());
    EXPECT_EQ(c_file.getBufSize(), 0);
    EXPECT_EQ(c_file.getRealFileSize(), 0);
    EXPECT_EQ(c_file.getStoredSize(), 0);
}

TEST(ServerTest, TestInsertTwoNonOverlappingSectors) {
    CapioFile c_file;
    c_file.insertSector(5, 7);
    c_file.insertSector(1, 3);
    const auto sectors = c_file.getSectors();
    EXPECT_EQ(sectors.size(), 2);
    auto it = sectors.begin();
    EXPECT_EQ(std::make_pair(1L, 3L), *it);
    std::advance(it, 1);
    EXPECT_EQ(std::make_pair(5L, 7L), *it);
}

TEST(ServerTest, TestInsertTwoOverlappingSectors) {
    CapioFile c_file;
    c_file.insertSector(2, 4);
    c_file.insertSector(1, 3);
    const auto sectors = c_file.getSectors();
    EXPECT_EQ(sectors.size(), 1);
    EXPECT_NE(std::find(sectors.begin(), sectors.end(), std::pair<off64_t, off64_t>{1L, 4L}),
              sectors.end());
}

TEST(ServerTest, TestInsertTwoOverlappingSectorsSameStart) {
    CapioFile c_file;
    c_file.insertSector(1, 4);
    c_file.insertSector(1, 3);
    const auto sectors = c_file.getSectors();
    EXPECT_EQ(sectors.size(), 1);
    EXPECT_NE(std::find(sectors.begin(), sectors.end(), std::pair<off64_t, off64_t>{1L, 4L}),
              sectors.end());
}

TEST(ServerTest, TestInsertTwoOverlappingSectorsSameEnd) {
    CapioFile c_file;
    c_file.insertSector(1, 4);
    c_file.insertSector(2, 4);
    const auto sectors = c_file.getSectors();
    EXPECT_EQ(sectors.size(), 1);
    EXPECT_NE(std::find(sectors.begin(), sectors.end(), std::pair<off64_t, off64_t>{1L, 4L}),
              sectors.end());
}

TEST(ServerTest, TestInsertTwoOverlappingSectorsNested) {
    CapioFile c_file;
    c_file.insertSector(1, 4);
    c_file.insertSector(2, 3);
    const auto sectors = c_file.getSectors();
    EXPECT_EQ(sectors.size(), 1);
    EXPECT_NE(std::find(sectors.begin(), sectors.end(), std::pair<off64_t, off64_t>{1L, 4L}),
              sectors.end());
}

namespace {

using Sectors = std::vector<std::pair<long, long>>;

/// @brief The sectors of @p file, in order
Sectors sectorsOf(CapioFile &file) {
    Sectors result;
    for (const auto &[start, end] : file.getSectors()) {
        result.emplace_back(start, end);
    }
    return result;
}

} // namespace

TEST(ServerTest, TestInsertManyDisjointSectors) {
    CapioFile file;
    file.insertSector(1, 3);
    file.insertSector(5, 7);
    file.insertSector(9, 11);
    EXPECT_EQ(sectorsOf(file), (Sectors{{1, 3}, {5, 7}, {9, 11}}));
}

TEST(ServerTest, TestInsertSectorCoveringOneSector) {
    CapioFile file;
    file.insertSector(2, 3);
    file.insertSector(1, 4);
    EXPECT_EQ(sectorsOf(file), (Sectors{{1, 4}}));
}

TEST(ServerTest, TestInsertSectorCoveringTwoSectors) {
    CapioFile file;
    file.insertSector(1, 3);
    file.insertSector(5, 7);
    file.insertSector(0, 10);
    EXPECT_EQ(sectorsOf(file), (Sectors{{0, 10}}));
}

TEST(ServerTest, TestInsertSectorOverlappingTwoSectors) {
    CapioFile file;
    file.insertSector(1, 3);
    file.insertSector(5, 7);
    file.insertSector(2, 6);
    EXPECT_EQ(sectorsOf(file), (Sectors{{1, 7}}));
}

TEST(ServerTest, TestInsertSectorFillingTheGapBetweenTwoSectors) {
    CapioFile file;
    file.insertSector(1, 3);
    file.insertSector(5, 7);
    file.insertSector(3, 5);
    EXPECT_EQ(sectorsOf(file), (Sectors{{1, 7}}));
}

TEST(ServerTest, TestInsertSectorAdjacentToThePreviousOne) {
    CapioFile file;
    file.insertSector(1, 3);
    file.insertSector(5, 7);
    file.insertSector(3, 4);
    EXPECT_EQ(sectorsOf(file), (Sectors{{1, 4}, {5, 7}}));
}

TEST(ServerTest, TestInsertSectorAdjacentToTheNextOne) {
    CapioFile file;
    file.insertSector(1, 3);
    file.insertSector(5, 7);
    file.insertSector(4, 5);
    EXPECT_EQ(sectorsOf(file), (Sectors{{1, 3}, {4, 7}}));
}

TEST(ServerTest, TestGetSectorEndAroundTwoSectors) {
    CapioFile file;
    file.insertSector(2, 4);
    EXPECT_EQ(file.getSectorEnd(1), CAPIO_SECTOR_NOT_FOUND);
    EXPECT_EQ(file.getSectorEnd(2), 4);
    EXPECT_EQ(file.getSectorEnd(5), CAPIO_SECTOR_NOT_FOUND);

    file.insertSector(6, 8);
    EXPECT_EQ(file.getSectorEnd(5), CAPIO_SECTOR_NOT_FOUND);
    EXPECT_EQ(file.getSectorEnd(7), 8);
    EXPECT_EQ(file.getSectorEnd(9), CAPIO_SECTOR_NOT_FOUND);
}

TEST(ServerTest, TestDestructionOfPermanentCapioFile) {
    auto *c_file = new CapioFile(false, true, 1000, 1);
    c_file->createBuffer("test.dat", true);
    delete c_file;
    EXPECT_TRUE(std::filesystem::exists("test.dat"));
    std::filesystem::remove("test.dat");
}

TEST(ServerTest, TestDestructionOfPermanentCapioFileDirectory) {
    auto *c_file = new CapioFile(true, true, 1000, 1);
    c_file->createBuffer("mydirectory", true);
    delete c_file;
    EXPECT_TRUE(std::filesystem::exists("mydirectory"));
    EXPECT_TRUE(std::filesystem::is_directory("mydirectory"));
    std::filesystem::remove("mydirectory");
}

TEST(ServerTest, TestCapioFileWaitForDataMultithreaded) {
    CapioFile file;

    SPSCQueue queue("test_queue", CAPIO_CACHE_LINES_DEFAULT, CAPIO_CACHE_LINE_SIZE_DEFAULT,
                    "test_wf");

    std::mutex _lock;
    _lock.lock();

    std::thread t([&_lock, &file, &queue] {
        _lock.lock();
        file.expandBuffer(1000);
        file.registerFirstWrite();

        EXPECT_FALSE(file.getBufSize() < 1000);
        char buffer[1000];
        for (std::size_t i = 0; i < 1000; ++i) {
            buffer[i] = 33 + (i % 93);
        }

        queue.write(buffer, 1000);
        // As write_handler: the bytes are in the buffer before their sector is recorded, so
        // anyone who sees the sector also sees the data
        file.read(queue, 0, 1000);
    });

    _lock.unlock();
    file.waitForData(1000);

    auto stored_size = file.getFileSize();
    EXPECT_EQ(stored_size, 1000);

    std::vector<char> buf(1000);
    file.copyData(0, buf.data(), 1000);
    for (std::size_t i = 0; i < 1000; ++i) {
        EXPECT_EQ(buf[i], 33 + (i % 93));
    }

    t.join();
}

TEST(ServerTest, TestCapioFileWaitForDataMultithreadedWithCommit) {
    CapioFile file;

    SPSCQueue queue("test_queue", CAPIO_CACHE_LINES_DEFAULT, CAPIO_CACHE_LINE_SIZE_DEFAULT,
                    "test_wf");

    std::mutex _lock;
    _lock.lock();

    std::thread t([&_lock, &file] {
        _lock.lock();
        file.setCommitted();
    });

    _lock.unlock();
    file.waitForData(1000);

    EXPECT_EQ(file.getFileSize(), 0);

    t.join();
}

TEST(ServerTest, TestCapioFileWaitForCompletion) {
    CapioFile file;

    std::mutex _lock;
    _lock.lock();

    std::thread t([&] {
        _lock.lock();
        file.expandBuffer(1000);
        file.registerFirstWrite();

        EXPECT_FALSE(file.getBufSize() < 1000);
        char buffer[1000];
        for (std::size_t i = 0; i < 1000; ++i) {
            buffer[i] = 33 + (i % 93);
        }

        file.read(std::string_view(buffer, 1000), 0);
        file.setCommitted();
    });

    _lock.unlock();
    file.waitForCommit();

    auto stored_size = file.getFileSize();
    EXPECT_EQ(stored_size, 1000);

    std::vector<char> buf(1000);
    file.copyData(0, buf.data(), 1000);
    for (std::size_t i = 0; i < 1000; ++i) {
        EXPECT_EQ(buf[i], 33 + (i % 93));
    }

    t.join();
}

TEST(ServerTest, TestCommitCapioFile) {
    auto file = new CapioFile(false, true, 1000, 1);
    file->createBuffer("test.dat", true);
    EXPECT_EQ(std::filesystem::file_size("test.dat"), 1000);
    file->close();
    file->dump();
    EXPECT_EQ(std::filesystem::file_size("test.dat"), 0);
    delete file;
    EXPECT_TRUE(std::filesystem::exists("test.dat"));
    std::filesystem::remove("test.dat");
}

TEST(ServerTest, TestDumpNotHomeNode) {
    auto file = new CapioFile(false, true, 1000, 1);
    file->createBuffer("test.dat", false);
    file->close();
    file->dump();
    delete file;
    EXPECT_FALSE(std::filesystem::exists("test.dat"));
}

TEST(ServerTest, TestCommitAndDeleteDirectory) {
    EXPECT_FALSE(std::filesystem::exists("mydir"));
    auto file = new CapioFile(true, true, 1000, 1);
    file->createBuffer("mydir", true);
    EXPECT_TRUE(std::filesystem::exists("mydir"));
    EXPECT_TRUE(std::filesystem::is_directory("mydir"));
    delete file;
    EXPECT_TRUE(std::filesystem::exists("mydir"));
    std::filesystem::remove("mydir");
}

TEST(ServerTest, TesMemcpyCapioFile) {
    CapioFile file;

    file.createBuffer("test.dat", true);

    // NOTE: here we only simulate a write operation on the file, without actually writing to _buf
    file.insertSector(0, 100);
    file.insertSector(100, 200);

    file.expandBuffer(2000);

    EXPECT_EQ(file.getStoredSize(), 200);
    EXPECT_EQ(file.getBufSize(), 2000);
}

TEST(ServerTest, TestCloseCapioFile) {
    CapioFile file(false, false, 0, 0);
    EXPECT_TRUE(file.closed()); // TEST for n_close_expected == -1

    CapioFile file1(false, false, 0, 10);
    EXPECT_FALSE(file1.closed());
    for (std::size_t i = 0; i < 10; ++i) {
        file1.open();
        EXPECT_FALSE(file1.closed());
        file1.close();
    }
    EXPECT_TRUE(file1.closed());
}

TEST(ServerTest, TestCloseWithoutOpenKeepsTheOpensAtZero) {
    // A descriptor inherited by a clone is closed without having been counted as an open: the
    // count of opens stays at zero, and the next open makes the file not deletable (#330)
    CapioFile file(false, false, 0, 2);
    EXPECT_TRUE(file.deletable());
    file.close();
    EXPECT_TRUE(file.deletable());
    EXPECT_FALSE(file.closed());
    file.open();
    EXPECT_FALSE(file.deletable());
    file.close();
    EXPECT_TRUE(file.deletable());
    EXPECT_TRUE(file.closed());
    file.close(); // past the expected closes: no longer the expected count
    EXPECT_FALSE(file.closed());
}

TEST(ServerTest, TestDirectoryEntryCount) {
    CapioFile directory(true, 3, false, CAPIO_DEFAULT_DIR_INITIAL_SIZE, 0);
    EXPECT_EQ(directory.getDirectoryExpectedFileCount(), 3U + 2U); // with "." and ".."
    EXPECT_EQ(directory.getCurrentDirectoryFileCount(), 0U);
    directory.incrementDirectoryFileCount();
    directory.incrementDirectoryFileCount(4);
    EXPECT_EQ(directory.getCurrentDirectoryFileCount(), 5U);
    // Nothing listed: no entry is removed, and the count does not change
    EXPECT_FALSE(directory.removeDirectoryEntry("missing"));
    EXPECT_EQ(directory.getCurrentDirectoryFileCount(), 5U);
}

TEST(ServerTest, TestCapioFileSeekData) {
    CapioFile file;

    EXPECT_EQ(file.seekData(100), -1);
    EXPECT_EQ(file.seekData(0), -1); // an empty file has no data

    file.insertSector(0, 1000);
    EXPECT_EQ(file.seekData(0), 0);
    EXPECT_EQ(file.seekData(100), 100);
    EXPECT_EQ(file.seekData(1000), -1); // the end of the file
    EXPECT_EQ(file.seekData(2000), -1);
    EXPECT_EQ(file.seekData(-1), -1);
    file.insertSector(2000, 3000);
    EXPECT_EQ(file.seekData(1500), 2000); // the data after the hole

    CapioFile file1;
    file1.insertSector(200, 300);
    EXPECT_EQ(file1.seekData(1), 200);
}

TEST(ServerTest, TestCapioFileSeekHole) {
    CapioFile file;

    EXPECT_EQ(file.seekHole(100), -1);
    EXPECT_EQ(file.seekHole(0), -1); // the end of an empty file
    file.insertSector(0, 1000);
    EXPECT_EQ(file.seekHole(0), 1000); // a sector that starts at the offset
    EXPECT_EQ(file.seekHole(100), 1000);
    EXPECT_EQ(file.seekHole(1000), -1);
    EXPECT_EQ(file.seekHole(2000), -1);
    file.insertSector(2000, 3000);
    EXPECT_EQ(file.seekHole(1500), 1500); // in a hole
    EXPECT_EQ(file.seekHole(2500), 3000);

    CapioFile file1;
    file1.insertSector(200, 300);
    EXPECT_EQ(file1.seekHole(1), 1);
}

TEST(ServerTest, TestAddAndRemoveFD) {
    CapioFile file;
    file.addFd(12345, 4);
    file.addFd(12345, 5);

    file.removeFd(12345, 6);
    EXPECT_EQ(file.getFds().size(), 2);
    file.removeFd(12345, 5);
    EXPECT_EQ(file.getFds().size(), 1);
    file.removeFd(12345, 4);
    EXPECT_EQ(file.getFds().size(), 0);
}

TEST(ServerTest, TestSetGetRealFileSize) {
    CapioFile file;
    EXPECT_EQ(file.getRealFileSize(), 0);
    file.setRealFileSize(1234);
    EXPECT_EQ(file.getRealFileSize(), 1234);
}

TEST(ServerTest, TestDeletePermanentDirectory) {
    const auto file = new CapioFile(true, true, 1000, 1);
    file->createBuffer("testDir", true);
    delete file;
    EXPECT_TRUE(std::filesystem::exists("testDir"));
    EXPECT_TRUE(std::filesystem::is_directory("testDir"));
    std::filesystem::remove("testDir");
}

TEST(ServerTest, TestFileSetCommitToFalse) {
    CapioFile file;
    file.setCommitted();
    EXPECT_TRUE(file.isCommitted());
    file.setCommitted(false);
    EXPECT_FALSE(file.isCommitted());
}

class MockBackend : public Backend {
  public:
    MockBackend() : Backend(HOST_NAME_MAX) {}

    void recv_file(char *shm, const long int bytes_expected, const std::string &source) override {
        for (long int i = 0; i < bytes_expected; ++i) {
            shm[i] = 33 + (i % 93);
        }
    }

    const std::set<std::string> get_nodes() override { return {node_name}; }
    void handshake_servers() override {}
    RemoteRequest read_next_request() override { return {nullptr, ""}; }
    void send_file(const char *message, int message_len, char *shm, long int nbytes,
                   const std::string &target) override {}
    void send_request(const char *message, int message_len, const std::string &target) override {}
    void connect_to(const std::string &target) override {}
};

class MockBackendTestFixture : public ::testing::Test {
  protected:
    void SetUp() override { backend = new MockBackend(); }

    void TearDown() override {
        delete backend;
        backend = nullptr;
    }
};

TEST_F(MockBackendTestFixture, TestReadFromNodeMockBackend) {

    CapioFile file1;
    file1.createBuffer("testDir", true);
    file1.registerFirstWrite();

    // The buffer grows to hold what is received
    file1.read("none", 0, 1000);
    EXPECT_EQ(file1.getStoredSize(), 1000);

    std::vector<char> buf(1000);
    file1.copyData(0, buf.data(), 1000);
    for (std::size_t i = 0; i < 1000; ++i) {
        EXPECT_EQ(buf[i], 33 + (i % 93));
    }
}

TEST(ServerTest, TestGetSectorEnd) {
    CapioFile file;

    EXPECT_EQ(file.getSectorEnd(1234), CAPIO_SECTOR_NOT_FOUND);

    file.insertSector(0, 1234);

    EXPECT_EQ(file.getSectorEnd(120), 1234);
    EXPECT_EQ(file.getSectorEnd(12000), CAPIO_SECTOR_NOT_FOUND);
}

TEST_F(MockBackendTestFixture, TestSimulateDirectoryStreaming) {

    constexpr int NUM_FILES_EXPECTED = 10;

    const std::filesystem::path CAPIO_DIR        = "/tmp";
    const std::filesystem::path stream_directory = CAPIO_DIR / "my_streaming_directory";

    storage_manager->createDirectory(1234, CAPIO_DIR);
    storage_manager->createDirectory(1234, stream_directory);

    std::mutex mutex_continue;

    std::thread t([&] {
        for (auto i = 0; i < NUM_FILES_EXPECTED; ++i) {
            mutex_continue.lock();
            const std::string filename = "file." + std::to_string(i);
            storage_manager->updateDirectory(1234, stream_directory / filename);
        }
    });

    const auto &file = storage_manager->get(stream_directory);

    long current_offset = 0;

    linux_dirent64 dirent{};

    file.waitForData(current_offset + sizeof(linux_dirent64));
    file.copyData(current_offset, reinterpret_cast<char *>(&dirent), sizeof(linux_dirent64));
    current_offset += sizeof(linux_dirent64);
    EXPECT_EQ(strcmp(dirent.d_name, "."), 0);
    bzero(&dirent, sizeof(linux_dirent64));

    file.waitForData(current_offset + sizeof(linux_dirent64));
    file.copyData(current_offset, reinterpret_cast<char *>(&dirent), sizeof(linux_dirent64));
    current_offset += sizeof(linux_dirent64);
    EXPECT_EQ(strcmp(dirent.d_name, ".."), 0);
    bzero(&dirent, sizeof(linux_dirent64));

    for (auto i = 0; i < NUM_FILES_EXPECTED; ++i) {

        file.waitForData(current_offset + sizeof(linux_dirent64));
        file.copyData(current_offset, reinterpret_cast<char *>(&dirent), sizeof(linux_dirent64));
        const std::string expected_filename = "file." + std::to_string(i);
        EXPECT_EQ(strcmp(dirent.d_name, expected_filename.c_str()), 0);
        bzero(&dirent, sizeof(linux_dirent64));
        mutex_continue.unlock();
        current_offset += sizeof(linux_dirent64);
    }

    t.join();

    storage_manager->remove(stream_directory);
    storage_manager->remove(CAPIO_DIR);
    storage_manager->remove("/"); // registered as the parent of CAPIO_DIR
}

TEST(CapioFileTest, theDataReadIsKeptWhenTheBufferGrows) {
    CapioFile file;
    file.createBuffer("read_grow.dat", false);
    file.read(std::string_view("abcd"), 0);
    file.expandBuffer(file.getBufSize() * 4 + 1);

    std::string data(4, '\0');
    file.copyData(0, data.data(), 4);
    EXPECT_EQ(data, "abcd");
    EXPECT_EQ(file.getSectorEnd(0), 4);
}

TEST(CapioFileTest, anEmptyReadFromANodeRecordsAnEmptyRange) {
    CapioFile file;
    file.createBuffer("read_empty.dat", false);
    file.read("none", 8, 0); // nothing is received: no backend is needed

    EXPECT_EQ(file.getSectorEnd(8), 8);
    file.useData(8, 0, [](const char *data) { EXPECT_EQ(data, nullptr); });
}

TEST(CapioFileTest, DestructionEndsAFileGuardWaitingForCommit) {
    auto *file = new CapioFile;
    std::promise<void> waiting;
    auto waiting_future = waiting.get_future();
    std::atomic<bool> returned{false};
    std::thread waiter([&] {
        CapioFileGuard wait(*file);
        waiting.set_value();
        wait.waitForCommit();
        returned = true;
    });
    waiting_future.wait();

    delete file;
    waiter.join();

    EXPECT_TRUE(returned.load());
}

TEST(CapioFileTest, DestructionEndsAFileGuardWaitingForData) {
    auto *file = new CapioFile;
    std::promise<void> waiting;
    auto waiting_future = waiting.get_future();
    std::atomic<bool> returned{false};
    std::thread waiter([&] {
        CapioFileGuard wait(*file);
        waiting.set_value();
        wait.waitForData(1);
        returned = true;
    });
    waiting_future.wait();

    delete file;
    waiter.join();

    EXPECT_TRUE(returned.load());
}

TEST(CapioFileTest, AFileGuardCanBeMovedResetAndInspected) {
    CapioFile file;
    file.createBuffer("waiter_move.dat", false);
    file.read("abc", 0);

    CapioFileGuard original(file);
    CapioFileGuard guarded_file(std::move(original));
    const CapioFileGuard &const_original     = original;
    const CapioFileGuard &const_guarded_file = guarded_file;

    EXPECT_THROW(original.file(), std::logic_error);
    EXPECT_THROW(const_original.file(), std::logic_error);
    EXPECT_THROW(original.waitForCommit(), std::logic_error);
    EXPECT_THROW(original.waitForData(0), std::logic_error);
    EXPECT_EQ(&guarded_file.file(), &file);
    EXPECT_EQ(&const_guarded_file.file(), &file);

    guarded_file.waitForData(3);
    file.setCommitted();
    guarded_file.waitForCommit();
    guarded_file.file().setPath("waiter_moved.dat");
    EXPECT_EQ(file.path(), "waiter_moved.dat");

    guarded_file.reset();
    guarded_file.reset();
    EXPECT_THROW(guarded_file.file(), std::logic_error);
    EXPECT_THROW(const_guarded_file.file(), std::logic_error);
}
