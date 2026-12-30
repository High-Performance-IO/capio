/**
 * @file requests.hpp
 * @brief Request codes, reply sentinels, and protocol flags for client-to-server and
 * server-to-server communication.
 *
 * Client requests are fixed-size ASCII messages (`CAPIO_REQ_MAX_SIZE` bytes) pushed into the
 * shared `request_buffer` CircularBuffer and dispatched by ClientRequestManager. Server-to-server
 * requests are NUL-terminated ASCII messages prefixed with a 4-digit code sent over the active
 * Backend and dispatched by RemoteListener.
 */
#ifndef CAPIO_COMMON_REQUESTS_HPP
#define CAPIO_COMMON_REQUESTS_HPP

/**
 * @name Client-to-server request codes
 * Codes registered in ClientRequestManager::handlerOf() to dispatch intercepted POSIX operations
 * from `libcapio_posix.so` (memory variant) and `libcapio_posix_fs.so` (FS variant).
 * @{
 */
/// @brief Check file existence/accessibility (`access`, `faccessat`, `faccessat2`).
constexpr const int CAPIO_REQUEST_ACCESS           = 0;
/// @brief Register a forked/cloned child thread and clone its open descriptor mappings (`clone`).
constexpr const int CAPIO_REQUEST_CLONE            = 1;
/// @brief Close a tracked file descriptor and evaluate on-close commit rules (`close`).
constexpr const int CAPIO_REQUEST_CLOSE            = 2;
/// @brief Create or open a memory-backed file or directory (`open`, `openat`, `creat`).
constexpr const int CAPIO_REQUEST_CREATE           = 3;
/// @brief Atomically create a memory-backed file with `O_CREAT | O_EXCL` semantics.
constexpr const int CAPIO_REQUEST_CREATE_EXCLUSIVE = 4;
/// @brief Duplicate a descriptor mapping and shared file offset (`dup`, `dup2`, `dup3`, `fcntl`).
constexpr const int CAPIO_REQUEST_DUP              = 5;
/// @brief Notify the server that a client thread or process is exiting (`exit`, `exit_group`).
constexpr const int CAPIO_REQUEST_EXIT_GROUP       = 6;
/// @brief Query `struct stat` metadata for an open memory-backed file descriptor (`fstat`).
constexpr const int CAPIO_REQUEST_FSTAT            = 7;
/// @brief Stream `linux_dirent` directory entries for a CAPIO directory (`getdents`).
constexpr const int CAPIO_REQUEST_GETDENTS         = 8;
/// @brief Stream `linux_dirent64` directory entries for a CAPIO directory (`getdents64`).
constexpr const int CAPIO_REQUEST_GETDENTS64       = 9;
/// @brief Register a client thread, its app name, variant (`M`/`F`), and (in FS mode) `CAPIO_DIR`.
constexpr const int CAPIO_REQUEST_HANDSHAKE_NAMED  = 10;
/// @brief Create a directory in CAPIO storage (`mkdir`, `mkdirat`).
constexpr const int CAPIO_REQUEST_MKDIR            = 11;
/// @brief Open an existing memory-backed file, waiting for a producer if required (`open`).
constexpr const int CAPIO_REQUEST_OPEN             = 12;
/// @brief Read a byte range from a memory-backed file via the thread's SPSC read queue (`read`).
constexpr const int CAPIO_REQUEST_READ             = 13;
/// @brief Rename a memory-backed file or directory (`rename`, `renameat`, `renameat2`).
constexpr const int CAPIO_REQUEST_RENAME           = 14;
/// @brief Update the server-side file offset for a descriptor (`lseek` with `SEEK_SET`/`SEEK_CUR`).
constexpr const int CAPIO_REQUEST_SEEK             = 15;
/// @brief Locate the next non-hole data offset at or after a given position (`SEEK_DATA`).
constexpr const int CAPIO_REQUEST_SEEK_DATA        = 16;
/// @brief Seek relative to the committed end-of-file (`SEEK_END`), waiting for commit if needed.
constexpr const int CAPIO_REQUEST_SEEK_END         = 17;
/// @brief Locate the next sparse hole at or after a given position (`SEEK_HOLE`).
constexpr const int CAPIO_REQUEST_SEEK_HOLE        = 18;
/// @brief Query `struct stat` metadata by virtual path (`stat`, `lstat`, `newfstatat`, `statx`).
constexpr const int CAPIO_REQUEST_STAT             = 19;
/// @brief Remove a file entry from CAPIO storage (`unlink`, `unlinkat`).
constexpr const int CAPIO_REQUEST_UNLINK           = 20;
/// @brief Write a byte range into a memory-backed file via the thread's SPSC write queue (`write`).
constexpr const int CAPIO_REQUEST_WRITE            = 21;
/// @brief Remove an empty directory from CAPIO storage (`rmdir`, `unlinkat` with `AT_REMOVEDIR`).
constexpr const int CAPIO_REQUEST_RMDIR            = 22;
/// @brief Perform a server-side copy between two memory-backed descriptors (`copy_file_range`).
constexpr const int CAPIO_REQUEST_COPY_FILE_RANGE  = 23;
/// @brief Wait for server permission before a client operates on a path (e.g. FS stat/access).
constexpr const int CAPIO_REQUEST_CONSENT          = 24;
/// @brief Wait in FS mode until the requested byte range or commit is visible on disk (`read`).
constexpr const int CAPIO_REQUEST_READ_FS          = 25;
/// @brief Register an FS-mode file creation or writable open and its producer status (`open`).
constexpr const int CAPIO_REQUEST_CREATE_FS        = 26;
/// @brief Register an FS-mode open of an existing file, waiting until it is created (`open`).
constexpr const int CAPIO_REQUEST_OPEN_FS          = 27;
/// @brief Coordinate an FS-mode rename across virtual paths or across the `CAPIO_DIR` boundary.
constexpr const int CAPIO_REQUEST_RENAME_FS        = 28;
/// @brief Send one chunk of a virtual path that exceeds a single `CAPIO_REQ_MAX_SIZE` message.
constexpr const int CAPIO_REQUEST_PATH_PART        = 29;
/// @brief Update permissions or ownership of a memory-backed file (`chmod`, `chown`, `fchmod`,
/// `fchown`).
constexpr const int CAPIO_REQUEST_SETATTR          = 30;
/// @brief Resize a memory-backed file (`truncate`, `ftruncate`).
constexpr const int CAPIO_REQUEST_TRUNCATE         = 31;

/// @brief Total number of client-to-server request codes (size of the dispatch table).
constexpr const int CAPIO_NR_REQUESTS = 32;
/// @}

/// @brief Sentinel passed in `CAPIO_REQUEST_SETATTR` for mode, UID, or GID fields that stay
/// unchanged.
constexpr const unsigned int CAPIO_ATTRIBUTE_UNCHANGED = static_cast<unsigned int>(-1);

/**
 * @name FS-mode producer registration flags
 * Passed in `CAPIO_REQUEST_CREATE_FS` to indicate whether the opening client becomes a producer.
 * @{
 */
/// @brief Read-only open, or descriptor inherited across `fork`.
constexpr const int CAPIO_FS_NOT_PRODUCED            = 0;
/// @brief File created or opened for writing by this client.
constexpr const int CAPIO_FS_PRODUCED                = 1;
/// @brief Writable descriptor inherited across `exec`.
constexpr const int CAPIO_FS_PRODUCED_IF_NO_PRODUCER = 2;
/// @}

/**
 * @name Client library variant tags
 * Sent in `CAPIO_REQUEST_HANDSHAKE_NAMED` so the server enforces a single variant per workflow.
 * @{
 */
/// @brief Memory-streaming library (`libcapio_posix.so`).
constexpr const char CAPIO_VARIANT_MEMORY = 'M';
/// @brief File-system-streaming library (`libcapio_posix_fs.so`).
constexpr const char CAPIO_VARIANT_FS     = 'F';
/// @}

/**
 * @name Special server-to-client reply sentinels
 * Negative 64-bit values returned on the response queue instead of a normal offset or size.
 * @{
 */
/// @brief Handshake rejected because the client library variant differs from the workflow's
/// variant.
constexpr const long long CAPIO_REPLY_VARIANT_REFUSED = -0x7ff000000000CA10LL;
/// @brief Handshake rejected because an FS client's `CAPIO_DIR` differs from the server's
/// `capio.root`.
constexpr const long long CAPIO_REPLY_ROOT_REFUSED    = -0x7ff000000000CA11LL;
/// @brief Path is excluded by CAPIO-CL rules; the client falls back to the kernel syscall.
constexpr const long long CAPIO_REPLY_EXCLUDED        = -0x7ff000000000CA12LL;
/// @brief Descriptor requested by `read` or `getdents` is not registered on the server.
constexpr const long long CAPIO_REPLY_BAD_DESCRIPTOR  = -0x7ff000000000CA13LL;
/// @brief Operation required a peer server that disconnected; the client fails the syscall with
/// `EIO`.
constexpr const long long CAPIO_REPLY_SERVER_LOST     = -0x7ff000000000CA14LL;
/// @}

/**
 * @name Server-to-server request codes
 * Prefixed as a 4-digit decimal code in backend messages and dispatched by RemoteListener.
 * @{
 */
/// @brief Request a byte range of a file from its home node.
constexpr const int CAPIO_SERVER_REQUEST_READ                   = 0;
/// @brief Reply to `CAPIO_SERVER_REQUEST_READ` carrying the transferred file data.
constexpr const int CAPIO_SERVER_REQUEST_READ_REPLY             = 1;
/// @brief Request `struct stat` metadata for a file from its home node.
constexpr const int CAPIO_SERVER_REQUEST_STAT                   = 2;
/// @brief Reply to `CAPIO_SERVER_REQUEST_STAT` carrying serialized `struct stat` fields.
constexpr const int CAPIO_SERVER_REQUEST_STAT_REPLY             = 3;
/// @brief Request a remote `copy_file_range` transfer between servers.
constexpr const int CAPIO_SERVER_REQUEST_COPY_FILE_RANGE        = 4;
/// @brief Reply to `CAPIO_SERVER_REQUEST_COPY_FILE_RANGE` with copied byte count or error.
constexpr const int CAPIO_SERVER_REQUEST_COPY_FILE_RANGE_REPLY  = 5;
/// @brief Broadcast that this server is the home node holding a newly created file.
constexpr const int CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE      = 6;
/// @brief Broadcast that a file has been removed or moved and its cached home should be forgotten.
constexpr const int CAPIO_SERVER_REQUEST_LOCATION_FORGET        = 7;
/// @brief Ask peer servers which node is the home node for a virtual path.
constexpr const int CAPIO_SERVER_REQUEST_LOCATION_QUERY         = 8;
/// @brief Reply to `CAPIO_SERVER_REQUEST_LOCATION_QUERY` identifying the home node.
constexpr const int CAPIO_SERVER_REQUEST_LOCATION_ANSWER        = 9;
/// @brief Forward an `unlink` operation to a file's home node.
constexpr const int CAPIO_SERVER_REQUEST_UNLINK                 = 10;
/// @brief Reply to `CAPIO_SERVER_REQUEST_UNLINK` with the result status.
constexpr const int CAPIO_SERVER_REQUEST_UNLINK_REPLY           = 11;
/// @brief Forward a `rename` operation to a file's home node.
constexpr const int CAPIO_SERVER_REQUEST_RENAME                 = 12;
/// @brief Reply to `CAPIO_SERVER_REQUEST_RENAME` with the result status.
constexpr const int CAPIO_SERVER_REQUEST_RENAME_REPLY           = 13;
/// @brief Forward written bytes for a remote file to its home node.
constexpr const int CAPIO_SERVER_REQUEST_WRITE                  = 14;
/// @brief Notify a file's home node that a remote client closed a descriptor on the file.
constexpr const int CAPIO_SERVER_REQUEST_CLOSE                  = 15;
/// @brief Notify a file's home node that a remote client opened or created a handle on the file.
constexpr const int CAPIO_SERVER_REQUEST_CREATE                 = 16;
/// @brief Forward permissions or ownership changes (`chmod`, `chown`) to a file's home node.
constexpr const int CAPIO_SERVER_REQUEST_SETATTR                = 17;
/// @brief Replicate a newly created directory entry to peer servers holding that directory.
constexpr const int CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD    = 18;
/// @brief Replicate a removed directory entry to peer servers holding that directory.
constexpr const int CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE = 19;
/// @brief Relay a control-service command from a monitor to a target peer server.
constexpr const int CAPIO_SERVER_REQUEST_CONTROL                = 20;
/// @brief Return the JSON reply of a relayed control-service command to the originating server.
constexpr const int CAPIO_SERVER_REQUEST_CONTROL_REPLY          = 21;
/// @brief Forward a `truncate`/`ftruncate` operation to a file's home node.
constexpr const int CAPIO_SERVER_REQUEST_TRUNCATE               = 22;
/// @brief Reply to `CAPIO_SERVER_REQUEST_TRUNCATE` with the resulting size or error.
constexpr const int CAPIO_SERVER_REQUEST_TRUNCATE_REPLY         = 23;

/// @brief Total number of server-to-server request codes (size of the remote dispatch table).
constexpr const int CAPIO_SERVER_NR_REQUEST = 24;
/// @}

#endif // CAPIO_COMMON_REQUESTS_HPP
