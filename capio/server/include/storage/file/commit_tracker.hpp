#ifndef CAPIO_SERVER_STORAGE_FILE_COMMIT_TRACKER_HPP
#define CAPIO_SERVER_STORAGE_FILE_COMMIT_TRACKER_HPP

#include <atomic>

/** @brief Owns the open, close, and directory-entry counts used by commit and removal rules. */
class CommitTracker {
    std::atomic<unsigned int> _n_close   = 0; ///< Current count of close operations
    std::atomic<unsigned int> _n_opens   = 0; ///< Current count of open operations
    std::atomic<unsigned int> _n_files   = 0; ///< Count of directory entries stored
    const unsigned int _n_files_expected = 0; ///< Target directory-entry count
    const unsigned int _n_close_expected = 0; ///< Target close count for commitment

    /**
     * @brief Decrement a counter if it is above zero.
     * @param counter The counter to decrement.
     */
    static void _decrementIfPositive(std::atomic<unsigned int> &counter);

  public:
    /** @brief Initialize counters with no close or directory-entry threshold. */
    CommitTracker();

    /**
     * @brief Initialize counters for a file.
     * @param n_close_expected Expected number of close calls.
     */
    explicit CommitTracker(unsigned int n_close_expected);

    /**
     * @brief Initialize counters for a directory.
     * @param n_files_expected Expected number of entries, excluding "." and "..".
     * @param n_close_expected Expected number of close calls.
     */
    CommitTracker(unsigned int n_files_expected, unsigned int n_close_expected);

    /** @brief Increment the open count. */
    void open();

    /**
     * @brief Increment the close count and decrement the open count without going below zero.
     */
    void close();

    /** @return true if the close count matches the expected count, or no count is expected. */
    [[nodiscard]] bool closed() const;

    /** @return true if the open count is zero. */
    [[nodiscard]] bool deletable() const;

    /**
     * @brief Increase the directory-entry count.
     * @param count The number to increase the count by.
     */
    void incrementDirectoryFileCount(unsigned int count = 1);

    /** @brief Decrease the directory-entry count without going below zero. */
    void decrementDirectoryFileCount();

    /** @return The current directory-entry count. */
    [[nodiscard]] unsigned int directoryFileCount() const;

    /** @return The expected directory-entry count, including "." and ".." when applicable. */
    [[nodiscard]] unsigned int expectedDirectoryFileCount() const;

    /** @return The current open count. */
    [[nodiscard]] unsigned int openCount() const;

    /** @return The current close count. */
    [[nodiscard]] unsigned int closeCount() const;
};

#endif // CAPIO_SERVER_STORAGE_FILE_COMMIT_TRACKER_HPP
