/**
 * @file commit_tracker.hpp
 * @brief Atomic open, close, and directory-entry counters for CapioFile commit and removal rules.
 */

#ifndef CAPIO_SERVER_STORAGE_FILE_COMMIT_TRACKER_HPP
#define CAPIO_SERVER_STORAGE_FILE_COMMIT_TRACKER_HPP

#include <atomic>

/**
 * @brief Owns the atomic open, close, and directory-entry counts used by commit and removal rules.
 *
 * `CapioFile` delegates counter updates and threshold predicates (`closed()`, `deletable()`) to
 * this class so close-based commit and unlink-safety decisions stay lock-free and self-contained.
 */
class CommitTracker {
    std::atomic<unsigned int> _n_close   = 0; ///< Current count of close operations.
    std::atomic<unsigned int> _n_opens   = 0; ///< Current count of active open descriptors.
    std::atomic<unsigned int> _n_files   = 0; ///< Count of directory entries currently stored.
    /// @brief Expected directory-entry count (including `.` and `..`).
    const unsigned int _n_files_expected = 0;
    const unsigned int _n_close_expected = 0; ///< Expected close count for commit-on-close rules.

    /**
     * @brief Atomically decrement a counter while it is greater than zero.
     * @param counter Counter to decrement safely without underflow.
     */
    static void _decrementIfPositive(std::atomic<unsigned int> &counter);

  public:
    /** @brief Initialize counters with no close or directory-entry threshold. */
    CommitTracker();

    /**
     * @brief Initialize counters for a regular file.
     * @param n_close_expected Expected number of close calls before commitment (0 means unset).
     */
    explicit CommitTracker(unsigned int n_close_expected);

    /**
     * @brief Initialize counters for a directory.
     *
     * Adds 2 to @p n_files_expected to account for the `"."` and `".."` directory entries.
     *
     * @param n_files_expected Expected number of entries, excluding `"."` and `".."`.
     * @param n_close_expected Expected number of close calls before commitment (0 means unset).
     */
    CommitTracker(unsigned int n_files_expected, unsigned int n_close_expected);

    /** @brief Atomically increment the open count. */
    void open();

    /**
     * @brief Atomically increment the close count and decrement the open count without underflow.
     *
     * The open count clamps at zero because a descriptor inherited across a clone can be closed
     * without having incremented the open count.
     */
    void close();

    /**
     * @brief Check whether the close-count commit threshold has been satisfied.
     * @return True if no close threshold was configured (`0`) or the close count equals it.
     */
    [[nodiscard]] bool closed() const;

    /**
     * @brief Check whether no open descriptors remain on the file.
     * @return True if the open count is zero.
     */
    [[nodiscard]] bool deletable() const;

    /**
     * @brief Increase the tracked directory-entry count.
     * @param count Amount by which to increment the directory-entry count.
     */
    void incrementDirectoryFileCount(unsigned int count = 1);

    /** @brief Decrease the tracked directory-entry count without going below zero. */
    void decrementDirectoryFileCount();

    /**
     * @brief Get the current directory-entry count.
     * @return Number of directory entries currently recorded.
     */
    [[nodiscard]] unsigned int directoryFileCount() const;

    /**
     * @brief Get the expected directory-entry count.
     * @return Target directory-entry count, including `"."` and `".."` when configured.
     */
    [[nodiscard]] unsigned int expectedDirectoryFileCount() const;

    /**
     * @brief Get the current open count.
     * @return Number of active opens tracked for the file.
     */
    [[nodiscard]] unsigned int openCount() const;

    /**
     * @brief Get the current close count.
     * @return Number of close operations recorded for the file.
     */
    [[nodiscard]] unsigned int closeCount() const;
};

#endif // CAPIO_SERVER_STORAGE_FILE_COMMIT_TRACKER_HPP
