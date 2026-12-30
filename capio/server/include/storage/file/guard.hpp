#ifndef CAPIO_SERVER_STORAGE_FILE_GUARD_HPP
#define CAPIO_SERVER_STORAGE_FILE_GUARD_HPP

#include "common/constants.hpp"
#include "common/platform.hpp"

class CapioFile;

/**
 * @class CapioFileGuard
 * @brief Keeps a CapioFile and its synchronization state alive during an asynchronous wait.
 *
 * Construction registers the guard with the file. Moving transfers that registration, and reset()
 * releases it. The guard ends its waits when the file is committed, has the requested data, or is
 * removed.
 */
class CapioFileGuard {
    const CapioFile *_file; ///< file whose synchronization state is kept alive
    bool _active = true;    ///< whether this guard owns a file wait registration

  public:
    /**
     * @brief Construct a guard for @p file
     * @param file file whose synchronization state is kept alive
     */
    explicit CapioFileGuard(const CapioFile &file);

    /**
     * @brief Transfer the file wait count to another guard
     * @param other guard whose ownership is transferred
     */
    CapioFileGuard(CapioFileGuard &&other) noexcept;

    /** @brief Release the guard, if it still owns the file wait count. */
    ~CapioFileGuard();

    CapioFileGuard(const CapioFileGuard &)            = delete;
    CapioFileGuard &operator=(const CapioFileGuard &) = delete;
    CapioFileGuard &operator=(CapioFileGuard &&)      = delete;

    /**
     * @brief Release the file wait count before another operation
     *
     * A reset guard is inert and cannot be used for another wait.
     */
    void reset();

    /**
     * @brief Access the file kept alive by this guard for mutation
     * @return the guarded file
     * @throws std::logic_error If this is a moved-from or reset guard
     */
    CapioFile &file();

    /**
     * @brief Access the file kept alive by this guard
     * @return the guarded file
     * @throws std::logic_error If this is a moved-from or reset guard
     */
    const CapioFile &file() const;

    /**
     * @brief Wait until the file is committed, or removed
     * @throws std::logic_error If this is a moved-from or reset guard
     */
    void waitForCommit() const;

    /**
     * @brief Wait until the file has data up to @p offset, or is committed, or removed
     * @param offset first byte that must be available
     * @throws std::logic_error If this is a moved-from or reset guard
     */
    void waitForData(off64_t offset) const;
};

#endif // CAPIO_SERVER_STORAGE_FILE_GUARD_HPP
