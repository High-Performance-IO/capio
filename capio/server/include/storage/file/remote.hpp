/**
 * @file remote.hpp
 * @brief Short-lived proxy forwarding CapioFile operations to a file's remote home server.
 */

#ifndef CAPIO_SERVER_STORAGE_FILE_REMOTE_HPP
#define CAPIO_SERVER_STORAGE_FILE_REMOTE_HPP

#include <filesystem>
#include <string>

#include "utils/types.hpp"

class CapioFile;
struct CSCopyFileRange_t;

/**
 * @class CapioRemoteFile
 * @brief Short-lived proxy forwarding CapioFile operations to a file's remote home server.
 *
 * `CapioFile` constructs a `CapioRemoteFile` on demand whenever `remoteHome()` resolves to another
 * server, routing reads, writes, metadata queries, and lifecycle operations over the server
 * backend without storing per-home state inside `CapioFile`. A home-node change therefore requires
 * no replacement of the underlying `CapioFile`.
 */
class CapioRemoteFile {
    const std::filesystem::path &_path; ///< Virtual path of the proxied file (borrowed reference).
    const std::string _home;            ///< Node name of the remote home server.

  public:
    /**
     * @brief Bind a proxy to a virtual path and its current remote home node.
     * @param path Virtual path of the file (must outlive this proxy).
     * @param home Node identifier of the remote home server.
     */
    CapioRemoteFile(const std::filesystem::path &path, std::string home);

    /**
     * @brief Forward data in `[offset, end)` held by @p file to the home server.
     *
     * Sends chunks bounded by `backend->max_file_transfer_size()` using
     * `CAPIO_SERVER_REQUEST_WRITE` and `backend->send_file()`. Does nothing when @p end is less
     * than or equal to @p offset (use `create()` to notify the home of an empty file creation).
     *
     * @param file Local CapioFile holding the buffered bytes.
     * @param offset Starting byte offset to forward.
     * @param end Exclusive ending byte offset to forward.
     */
    void forwardData(const CapioFile &file, off64_t offset, off64_t end) const;

    /** @brief Notify the home server via `CAPIO_SERVER_REQUEST_CREATE` that a local producer
     * created the file. */
    void create() const;

    /** @brief Notify the home server via `CAPIO_SERVER_REQUEST_CLOSE` that a local producer closed
     * the file. */
    void close() const;

    /**
     * @brief Ask the home server to unlink the file.
     *
     * When @p tid is non-negative, registers an expected numeric reply in `remote_replies` so the
     * home's answer completes the client request; when @p tid is negative (e.g., dropping a file
     * replaced by a rename), sends `id = -1` with no reply expected.
     *
     * @param tid Client thread ID awaiting the reply, or a negative value when no client waits.
     */
    void unlink(int tid) const;

    /**
     * @brief Ask the home server to rename the file to @p newpath for client @p tid.
     *
     * Registers an expected numeric reply in `remote_replies` and sends
     * `CAPIO_SERVER_REQUEST_RENAME`. An empty @p newpath tells the home the file left `CAPIO_DIR`.
     *
     * @param tid Client thread ID awaiting the rename reply.
     * @param newpath Destination virtual path, or empty if the file leaves `CAPIO_DIR`.
     */
    void rename(int tid, const std::filesystem::path &newpath) const;

    /**
     * @brief Ask the home server to truncate the file to zero length for client @p tid.
     *
     * Registers an expected numeric reply in `remote_replies` and sends
     * `CAPIO_SERVER_REQUEST_TRUNCATE`.
     *
     * @param tid Client thread ID awaiting the truncate reply.
     */
    void truncate(int tid) const;

    /**
     * @brief Serve a read of @p count bytes from local cache @p file or delegate to the home node.
     *
     * Answers locally if @p file is committed and covers the requested range (or reaches EOF), or
     * if the requested range is already buffered locally; otherwise forwards the read to the home
     * server via `handle_remote_read_request()`.
     *
     * @param file Local cached copy of the file.
     * @param tid Client thread ID requesting the read.
     * @param fd Client file descriptor number.
     * @param count Number of bytes requested.
     */
    void serve(CapioFile &file, int tid, int fd, off64_t count) const;

    /**
     * @brief Serve up to @p count bytes of directory entries from @p file or delegate to the home.
     *
     * Mirrors `serve()` for directory listings, answering locally via `send_dirent_to_client()` or
     * cached buffer bytes when available and delegating to `handle_remote_read_request()`
     * otherwise.
     *
     * @param file Local cached copy of the directory.
     * @param tid Client thread ID requesting directory entries.
     * @param fd Client directory file descriptor number.
     * @param count Maximum number of bytes requested.
     */
    void getdents(CapioFile &file, int tid, int fd, off64_t count) const;

    /**
     * @brief Query the home server for the file's `struct stat` and reply to client @p tid.
     * @param tid Client thread ID awaiting the stat reply.
     */
    void stat(int tid) const;

    /**
     * @brief Forward permission and ownership changes to the home server without waiting for a
     * reply.
     * @param mode New permission bits, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     * @param uid New owner UID, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     * @param gid New group GID, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     */
    void setAttributes(mode_t mode, uid_t uid, gid_t gid) const;

    /**
     * @brief Delegate a `copy_file_range` whose input file lives on the home server.
     * @param copy Copy-file-range request descriptor.
     */
    void copyFileRange(const CSCopyFileRange_t &copy) const;

    /** @brief Publish commitment of the file in CAPIO-CL so the remote home node observes it. */
    void publishCommit() const;
};

#endif // CAPIO_SERVER_STORAGE_FILE_REMOTE_HPP
