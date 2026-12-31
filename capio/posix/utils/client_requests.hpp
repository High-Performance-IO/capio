/**
 * @file client_requests.hpp
 * @brief Per-thread IPC client (`ClientRequests`) sending POSIX requests to `capio_server` over
 * shared-memory queues.
 */
#ifndef CAPIO_POSIX_UTILS_CLIENT_REQUESTS_HPP
#define CAPIO_POSIX_UTILS_CLIENT_REQUESTS_HPP

#include <filesystem>
#include <string>
#include <string_view>

#include <sys/stat.h>
#include <sys/types.h>

#include "common/constants.hpp"
#include "common/queue.hpp"
#include "common/requests.hpp"

/**
 * @brief Per-thread IPC interface for sending POSIX requests to `capio_server` and reading replies.
 *
 * Owned by `ThreadContext` and accessed through the thread-local `client_requests` pointer. Every
 * request is formatted as a fixed-size `CAPIO_REQ_MAX_SIZE` ASCII message (`"%04d %ld ..."`) and
 * pushed into the shared client-to-server `CircularBuffer<char>` (`SHM_COMM_CHAN_NAME`); replies
 * arrive on a per-thread `CircularBuffer<off64_t>` (`SHM_COMM_CHAN_NAME_RESP` + thread ID).
 *
 * Path-bearing requests translate normalized client paths under `CAPIO_DIR` into server-side
 * virtual paths via `PathResolver::virtualPath()` and automatically split long paths into
 * `CAPIO_REQUEST_PATH_PART` chunks.
 */
class ClientRequests {
    const long _tid; ///< Thread ID embedded in every outgoing request header.

    /**
     * @brief Format and enqueue a fixed-size request message (`"%04d %ld"` + formatted suffix).
     *
     * Every outgoing request passes through this helper, writing `CAPIO_REQ_MAX_SIZE` bytes to
     * `_requests`.
     *
     * @param code `CAPIO_REQUEST_*` operation code.
     * @param format `printf`-style format string for the remaining arguments (typically prefixed
     * with a leading space), followed by any variadic arguments.
     */
    void send(const int code, const char *format, ...) __attribute__((format(printf, 3, 4)));

    /**
     * @brief Send a path-bearing request (`open`, `stat`, `mkdir`, `rename`, ...), splitting long
     * paths into `CAPIO_REQUEST_PATH_PART` chunks when needed.
     *
     * Formats `"%04d %ld <arguments><path>"` with the path placed last so the server can parse
     * paths containing spaces via `%n`. Because each slot is `CAPIO_REQ_MAX_SIZE` (256) bytes,
     * paths that would overflow a single message are preceded by as many `CAPIO_REQUEST_PATH_PART`
     * messages as necessary; the server buffers per-thread chunks and reassembles them when the
     * final request arrives. For example, a 600-byte `open` path produces:
     *
     * @code
     *   PATH_PART <tid> <first ~244 bytes of the path>
     *   PATH_PART <tid> <next ~244 bytes>
     *   OPEN      <tid> <fd> <the last ~112 bytes>
     * @endcode
     *
     * Descriptor-based requests do not need chunking because the server tracks open descriptor
     * paths internally.
     *
     * @param code `CAPIO_REQUEST_*` operation code for the final request.
     * @param arguments Pre-formatted fixed arguments preceding the path (empty or ending with a
     * trailing space).
     * @param path Virtual path (or concatenated virtual paths for `rename` / `renameFs`).
     */
    void pathRequest(const int code, const std::string &arguments, const std::string_view path);

    /**
     * @brief Read a serialized `struct stat` reply from `_responses`.
     *
     * @return `struct stat` returned by the server.
     */
    struct stat readStat();

  protected:
    // the unit tests read the requests, and write the answers of the server
    CircularBuffer<off64_t> _responses; ///< Per-thread shared-memory reply queue from the server.
    CircularBuffer<char> _requests;     ///< Shared client-to-server request queue.

  public:
    /**
     * @brief Open the shared request queue and the per-thread response queue for @p tid.
     *
     * @param tid Thread ID owning the response queue and identifying outgoing requests.
     */
    explicit ClientRequests(const long tid);

    /**
     * @brief Query whether a file exists at @p path (`CAPIO_REQUEST_ACCESS`).
     *
     * @param path Normalized CAPIO path to check.
     * @return `0` if the file exists, `-1` if it does not, or `CAPIO_REPLY_EXCLUDED` if excluded
     * by CAPIO-CL rules.
     */
    off64_t access(const std::filesystem::path &path);

    /**
     * @brief Notify the server that this thread cloned a child (`CAPIO_REQUEST_CLONE`, no reply).
     *
     * @param child_tid Thread/process ID of the newly cloned child.
     */
    void clone(const long child_tid);

    /**
     * @brief Notify the server that a tracked descriptor was closed (`CAPIO_REQUEST_CLOSE`,
     * no reply).
     *
     * @param fd Closed descriptor number.
     * @param error FS variant: positive errno from flushing/closing @p fd, or `0` on success.
     */
    void close(const int fd, const long error = 0);

    /**
     * @brief Memory variant: rename a CAPIO file or directory (`CAPIO_REQUEST_RENAME`).
     *
     * Sends the old virtual path length followed by the concatenated old and new virtual paths
     * (omitting the new path when @p new_is_capio is `false` so the file leaves server storage).
     *
     * @param old_path Current normalized CAPIO path.
     * @param newpath Target normalized path.
     * @param new_is_capio Whether @p newpath lies inside `CAPIO_DIR`.
     * @return `0` on success, or `1` if the server does not hold @p old_path.
     */
    off64_t rename(const std::filesystem::path &old_path, const std::filesystem::path &newpath,
                   const bool new_is_capio);

    /**
     * @brief FS variant: report a completed rename to the server (`CAPIO_REQUEST_RENAME_FS`,
     * no reply).
     *
     * Encodes `old_is_capio`, `new_is_capio`, and the old virtual path length followed by the
     * concatenated virtual paths (omitting whichever side lies outside `CAPIO_DIR`).
     *
     * @param old_path Original normalized path.
     * @param old_is_capio Whether @p old_path was inside `CAPIO_DIR`.
     * @param new_path Destination normalized path.
     * @param new_is_capio Whether @p new_path is inside `CAPIO_DIR`.
     */
    void renameFs(const std::filesystem::path &old_path, const bool old_is_capio,
                  const std::filesystem::path &new_path, const bool new_is_capio);

    /**
     * @brief Memory variant: create or open a file on the server (`CAPIO_REQUEST_CREATE`).
     *
     * @param fd Client descriptor opened for the file.
     * @param path Normalized CAPIO path of the file.
     * @param mode Initial permission bits (or `CAPIO_ATTRIBUTE_UNCHANGED`).
     * @return Server reply (file size or status/sentinel code).
     */
    off64_t create(const int fd, const std::filesystem::path &path,
                   const mode_t mode = static_cast<mode_t>(CAPIO_ATTRIBUTE_UNCHANGED));

    /**
     * @brief FS variant: register a file open, creation, or directory creation with the server
     * (`CAPIO_REQUEST_CREATE_FS`, no reply).
     *
     * @param path Normalized CAPIO path.
     * @param fd Open descriptor number, or `-1` when no descriptor is opened (e.g. `mkdir`).
     * @param produced Producer registration flag (`CAPIO_FS_NOT_PRODUCED`, `CAPIO_FS_PRODUCED`,
     * or `CAPIO_FS_PRODUCED_IF_NO_PRODUCER`).
     */
    void createFs(const std::filesystem::path &path, const int fd, const int produced);

    /**
     * @brief Memory variant: exclusively create a file (`O_CREAT | O_EXCL`,
     * `CAPIO_REQUEST_CREATE_EXCLUSIVE`).
     *
     * @param fd Client descriptor allocated for the file.
     * @param path Normalized CAPIO path of the file.
     * @param mode Initial permission bits (or `CAPIO_ATTRIBUTE_UNCHANGED`).
     * @return Server reply indicating creation success, existing-file failure, or exclusion.
     */
    off64_t createExclusive(const int fd, const std::filesystem::path &path,
                            const mode_t mode = static_cast<mode_t>(CAPIO_ATTRIBUTE_UNCHANGED));

    /**
     * @brief Notify the server that a descriptor was duplicated (`CAPIO_REQUEST_DUP`, no reply).
     *
     * @param old_fd Existing descriptor number.
     * @param new_fd Duplicated descriptor number.
     */
    void dup(const int old_fd, const int new_fd);

    /**
     * @brief Notify the server that this thread or process is exiting
     * (`CAPIO_REQUEST_EXIT_GROUP`, no reply).
     */
    void exitGroup();

    /**
     * @brief Request directory entries from the server (`CAPIO_REQUEST_GETDENTS` /
     * `CAPIO_REQUEST_GETDENTS64`).
     *
     * Also transmits `fd_table->offset(fd)` so the FS server knows where to resume directory
     * listing on disk.
     *
     * @param fd Open CAPIO directory descriptor.
     * @param count Requested number of bytes.
     * @param is64bit `true` for `getdents64` (`linux_dirent64`), `false` for `getdents`
     * (`linux_dirent`).
     * @return End offset up to which directory data was streamed, or a `CAPIO_REPLY_*` sentinel.
     */
    off64_t getdents(const int fd, const off64_t count, bool is64bit);

    /**
     * @brief Register this thread with `capio_server` and wait for handshake acceptance
     * (`CAPIO_REQUEST_HANDSHAKE_NAMED`).
     *
     * Sends the process ID, application name, @p wait flag, compiled library variant
     * (`CAPIO_VARIANT_MEMORY` or `CAPIO_VARIANT_FS`), and—in FS mode—the real `CAPIO_DIR` path so
     * the server can configure or verify its streaming root. Prints a diagnostic to `stderr` and
     * terminates the process via `Kernel::exitGroup(EXIT_FAILURE)` if the server replies with
     * `CAPIO_REPLY_VARIANT_REFUSED` or `CAPIO_REPLY_ROOT_REFUSED`.
     *
     * @param pid Process ID of the calling thread.
     * @param app_name Application name (`CAPIO_APP_NAME` or `CAPIO_DEFAULT_APP_NAME`).
     * @param wait Whether the server should defer its reply until the parent's
     * `CAPIO_REQUEST_CLONE` for this thread has been processed.
     */
    void handshake(const long pid, const std::string &app_name, const bool wait = false);

    /**
     * @brief Memory variant: update permission bits or ownership (`CAPIO_REQUEST_SETATTR`).
     *
     * Targets the open descriptor @p fd when `fd >= 0`, or @p path when `fd < 0`. Any attribute
     * equal to `CAPIO_ATTRIBUTE_UNCHANGED` is preserved by the server.
     *
     * @param fd Open descriptor number, or `-1` to address by @p path.
     * @param path Normalized CAPIO path (used only when @p fd is negative).
     * @param mode New mode bits, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     * @param uid New owner UID, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     * @param gid New group GID, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     * @return `0` on success, `-1` if the file does not exist, or `CAPIO_REPLY_EXCLUDED`.
     */
    off64_t setattr(const int fd, const std::filesystem::path &path, const mode_t mode,
                    const uid_t uid, const gid_t gid);

    /**
     * @brief Memory variant: fetch `struct stat` metadata for an open descriptor
     * (`CAPIO_REQUEST_FSTAT`).
     *
     * @param fd Open CAPIO descriptor.
     * @return `struct stat` returned by the server.
     */
    struct stat fstat(const int fd);

    /**
     * @brief Memory variant: create a directory in server storage (`CAPIO_REQUEST_MKDIR`).
     *
     * @param path Normalized CAPIO directory path.
     * @param mode Initial permission bits (or `CAPIO_ATTRIBUTE_UNCHANGED`).
     * @return `0` on creation, `1` if the directory already exists, or a `CAPIO_REPLY_*` sentinel.
     */
    off64_t mkdir(const std::filesystem::path &path,
                  const mode_t mode = static_cast<mode_t>(CAPIO_ATTRIBUTE_UNCHANGED));

    /**
     * @brief Memory variant: open an existing file on the server (`CAPIO_REQUEST_OPEN`).
     *
     * @param fd Client descriptor opened for the file.
     * @param path Normalized CAPIO file path.
     * @return Server reply (file size, negative error indicator, or `CAPIO_REPLY_*` sentinel).
     */
    off64_t open(const int fd, const std::filesystem::path &path);

    /**
     * @brief Memory variant: truncate an open file to zero length (`CAPIO_REQUEST_TRUNCATE`).
     *
     * @param fd Open CAPIO descriptor.
     * @return `0` on success, or `-1` if the descriptor is unknown.
     */
    off64_t truncate(int fd);

    /**
     * @brief Memory variant: request a server-side `copy_file_range` between two CAPIO
     * descriptors (`CAPIO_REQUEST_COPY_FILE_RANGE`).
     *
     * Copies up to @p count bytes (bounded by available data after @p offset_in) without modifying
     * either descriptor's file offset.
     *
     * @param fd_in Source CAPIO descriptor.
     * @param fd_out Destination CAPIO descriptor.
     * @param offset_in Starting byte offset in @p fd_in.
     * @param offset_out Starting byte offset in @p fd_out.
     * @param count Maximum number of bytes to copy.
     * @return Number of bytes copied (`0` at EOF), or a negative error / `CAPIO_REPLY_*` sentinel.
     */
    off64_t copyFileRange(const int fd_in, const int fd_out, const off64_t offset_in,
                          const off64_t offset_out, const off64_t count);

    /**
     * @brief FS variant: wait for and check whether an existing file at @p path may be opened
     * (`CAPIO_REQUEST_OPEN_FS`).
     *
     * @param path Normalized CAPIO path.
     * @return `true` if the server allows the open to proceed, `false` otherwise.
     */
    bool openFs(const std::filesystem::path &path);

    /**
     * @brief Memory variant: request up to @p count bytes from @p fd via the thread's read queue
     * (`CAPIO_REQUEST_READ`).
     *
     * @param fd Open CAPIO file descriptor.
     * @param count Number of bytes requested.
     * @return End offset up to which the server streamed data, or a `CAPIO_REPLY_*` sentinel.
     */
    off64_t read(const int fd, const off64_t count);

    /**
     * @brief Memory variant: locate the next data offset at or after @p offset
     * (`CAPIO_REQUEST_SEEK_DATA`, `lseek` with `SEEK_DATA`).
     *
     * @param fd Open CAPIO file descriptor.
     * @param offset Starting byte offset.
     * @return New file offset, or a negative error code.
     */
    off64_t seekData(const int fd, const off64_t offset);

    /**
     * @brief Memory variant: query the committed end-of-file size for `SEEK_END`
     * (`CAPIO_REQUEST_SEEK_END`).
     *
     * Reads a `struct stat` reply from the server via `readStat()` and returns its `st_size`.
     *
     * @param fd Open CAPIO file descriptor.
     * @return File size in bytes (`st_size`).
     */
    off64_t seekEnd(const int fd);

    /**
     * @brief Memory variant: locate the next sparse hole at or after @p offset
     * (`CAPIO_REQUEST_SEEK_HOLE`, `lseek` with `SEEK_HOLE`).
     *
     * @param fd Open CAPIO file descriptor.
     * @param offset Starting byte offset.
     * @return New file offset, or a negative error code.
     */
    off64_t seekHole(const int fd, const off64_t offset);

    /**
     * @brief Update the server's tracked file offset for @p fd (`CAPIO_REQUEST_SEEK`).
     *
     * @param fd Open CAPIO file descriptor.
     * @param offset New byte offset.
     * @return Server acknowledgment value.
     */
    off64_t seek(const int fd, const off64_t offset);

    /**
     * @brief Memory variant: fetch `struct stat` metadata for @p path (`CAPIO_REQUEST_STAT`).
     *
     * @param path Normalized CAPIO path.
     * @return `struct stat` returned by the server.
     */
    struct stat stat(const std::filesystem::path &path);

    /**
     * @brief Remove a file entry from CAPIO storage (`CAPIO_REQUEST_UNLINK`).
     *
     * @param path Normalized CAPIO file path.
     * @return Non-negative on removal, negative if the file does not exist, or
     * `CAPIO_REPLY_EXCLUDED`.
     */
    off64_t unlink(const std::filesystem::path &path);

    /**
     * @brief Remove an empty directory from CAPIO storage (`CAPIO_REQUEST_RMDIR`).
     *
     * @param dir_path Normalized CAPIO directory path.
     * @return `1` if removed, `2` if no such directory existed on the server, or
     * `CAPIO_REPLY_EXCLUDED`.
     */
    off64_t rmdir(const std::filesystem::path &dir_path);

    /**
     * @brief Memory variant: notify the server that @p count bytes are ready in the write SPSC
     * queue for @p fd (`CAPIO_REQUEST_WRITE`, no reply).
     *
     * @param fd Open CAPIO file descriptor.
     * @param count Number of bytes written into the write queue.
     */
    void write(const int fd, const off64_t count);

    /**
     * @brief FS variant: wait until the server permits a metadata/path operation on @p path
     * (`CAPIO_REQUEST_CONSENT`).
     *
     * @param path Normalized CAPIO path.
     * @param source_func Calling handler name, recorded in debug logs.
     * @return Server consent code (non-zero indicates the consent may be cached by the client).
     */
    off64_t consentToProceed(const std::filesystem::path &path, const std::string &source_func);

    /**
     * @brief FS variant: wait until bytes up to @p end_of_read are visible on disk for @p fd
     * (`CAPIO_REQUEST_READ_FS`).
     *
     * Sends only the descriptor number; the server resolves the path recorded when @p fd was
     * opened.
     *
     * @param fd Open CAPIO file descriptor.
     * @param end_of_read Exclusive end offset (in bytes) required by the read.
     * @return Highest offset confirmed readable on disk, or `-1` once the file is committed.
     */
    off64_t readFs(const int fd, const off64_t end_of_read);
};

/**
 * @brief Thread-local pointer to the calling thread's `ClientRequests` instance.
 *
 * Points into `ThreadContext::_requests`; `nullptr` until `ThreadContext::initialize()` sets it up.
 */
inline thread_local ClientRequests *client_requests = nullptr;

#endif // CAPIO_POSIX_UTILS_CLIENT_REQUESTS_HPP
