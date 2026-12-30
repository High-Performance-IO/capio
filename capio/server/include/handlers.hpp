/**
 * @file handlers.hpp
 * @brief Declarations and wire-protocol specifications for all client-to-server request handlers
 * and their handler helpers.
 *
 * Each handler family is implemented in its own translation unit under `src/handlers/`, and
 * `ClientRequestManager` (`src/client_request_manager.cpp`) maps each `CAPIO_REQUEST_*` code to
 * its handler. Path-bearing requests always place the path last so spaces are preserved, and
 * handlers extract trailing paths with `request_text()` (or `fs_request_path()` in FS mode), which
 * reassembles any preceding `CAPIO_REQUEST_PATH_PART` chunks for that thread.
 */
#ifndef CAPIO_SERVER_HANDLERS_HPP
#define CAPIO_SERVER_HANDLERS_HPP

#include "capiocl/engine.h"
#include "client-manager/manager.hpp"
#include "common/requests.hpp"
#include "remote/backend.hpp"
#include "remote/handlers/copy_file_range.hpp"
#include "remote/home_node_service.hpp"
#include "remote/requests.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/fs_root.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/types.hpp"

/* ---------------------------------------------------------------- access */

/**
 * @brief Handle `CAPIO_REQUEST_ACCESS`: check whether a virtual path exists in CAPIO.
 *
 * - **Wire format:** `"<tid> <path>"` (path reassembled via `request_text()`).
 * - **Mode:** Memory variant only (FS clients use `CAPIO_REQUEST_CONSENT`).
 * - **Behavior:** Checks CAPIO-CL exclusion, then performs a non-blocking local lookup in
 *   `HomeNodeService::getHome(path)`. Spawns no async waiter.
 * - **Reply:** `CAPIO_REPLY_EXCLUDED` if excluded, `0` if a home node is known, or `-1` otherwise.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void access_handler(const char *const str);

/* ---------------------------------------------------------------- clone */

/**
 * @brief Handle `CAPIO_REQUEST_CLONE`: clone open descriptor mappings and unblock a child thread.
 *
 * - **Wire format:** `"<parent_tid> <child_tid>"`.
 * - **Mode:** Both variants (clones memory-variant descriptor state via `StorageManager::clone()`
 *   and releases any child waiting in `CloneGate` via `ClientManager::unlockClonedChild()`).
 * - **Behavior:** Copies descriptor mappings from `parent_tid` to `child_tid` and allows the
 * child's handshake waiter to reply `1`. Spawns no async waiter.
 * - **Reply:** None.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void clone_handler(const char *const str);

/* ---------------------------------------------------------------- close */

/**
 * @brief Close a memory-variant file descriptor and evaluate on-close commit rules.
 *
 * Decrements the open count on the `CapioFile`, forwards the close to a remote home node if the
 * file is a non-directory produced by @p tid, triggers `CapioFile::commitOnClose()` for regular
 * files with the `ON_CLOSE` commit rule once all descriptors are closed, and removes `(tid, fd)`
 * from `StorageManager`. Closing a directory does not commit it (`ON_CLOSE` directories commit on
 * producer exit).
 *
 * @param tid client thread ID
 * @param fd client file descriptor
 */
void handle_close(int tid, int fd);

/**
 * @brief Handle `CAPIO_REQUEST_CLOSE`: close a tracked descriptor in memory or FS mode.
 *
 * - **Wire format:** `"<tid> <fd> [error]"` (`error` defaults to `0` and carries the kernel
 *   `close()` error code in FS mode so failed closes do not commit incomplete data).
 * - **Mode:** Both variants. Dispatches to `FsStorageManager::closed()` when
 *   `FsStorageManager::ownsDescriptor(pid, fd)` is true; otherwise calls handle_close().
 * - **Behavior:** Evaluates `ON_CLOSE` commit rules and removes the descriptor mapping. Spawns no
 *   async waiter.
 * - **Reply:** None.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void close_handler(const char *str);

/* ---------------------------------------------------------------- copy_file_range */

/**
 * @brief Perform a memory-variant `copy_file_range` from an input file hosted on this server.
 *
 * If the input is committed or @p is_prod is true, or (for firable/`no_update` files) the entire
 * requested `[offset_in, offset_in + count)` range is already available in the sector covering
 * `offset_in`, copies immediately via `copy_file_range_data()`. Otherwise acquires a
 * `CapioFileGuard` via `StorageManager::createFileGuard()` and spawns a non-releasable
 * `ThreadManager::startWaiter()` thread waiting for commit or data, resets the guard, re-checks
 * file existence, and copies (or replies `0` if the file was removed).
 *
 * @param copy parsed copy request parameters (`tid`, descriptors, paths, offsets, and byte count)
 * @param is_prod `true` if the requesting client is a producer of the input file (which sees the
 *                input as complete)
 */
void handle_local_copy_file_range(const CSCopyFileRange_t &copy, const bool is_prod);

/**
 * @brief Handle `CAPIO_REQUEST_COPY_FILE_RANGE`: copy a byte range between two memory-backed files.
 *
 * - **Wire format:** `"<tid> <fd_in> <fd_out> <offset_in> <offset_out> <count>"`.
 * - **Mode:** Memory variant only.
 * - **Behavior:** Resolves input and output paths from `StorageManager`, checks producer status on
 *   the input, and calls `serve_when_file_exists()` -> `CapioFile::copyFileRange()`. May spawn an
 *   async waiter via `after_home_is_known()` (waiting for input creation) or
 *   handle_local_copy_file_range() (waiting for commit/data with a `CapioFileGuard`), or forward
 *   the copy to a remote home node.
 * - **Reply:** Number of bytes copied (`off64_t`), `0` at EOF or if removed, or
 *   `CAPIO_REPLY_SERVER_LOST` if a remote home disconnects.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void copy_file_range_handler(const char *const str);

/* ---------------------------------------------------------------- dup */

/**
 * @brief Handle `CAPIO_REQUEST_DUP`: duplicate a descriptor mapping and shared offset.
 *
 * - **Wire format:** `"<tid> <old_fd> <new_fd>"`.
 * - **Mode:** Both variants. No-op when `old_fd == new_fd`. Duplicates in `FsStorageManager` if
 *   owned there, otherwise in `StorageManager` if tracked there.
 * - **Behavior:** Updates server-side descriptor tables only. Spawns no async waiter.
 * - **Reply:** None.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void dup_handler(const char *const str);

/* ---------------------------------------------------------------- exit */

/**
 * @brief Commit `ON_TERMINATION` outputs and release all server state owned by exiting thread @p
 * tid.
 *
 * Iterates over `ClientManager::getProducedFiles(tid)` and commits any path with rule
 * `ON_TERMINATION` (plus `ON_CLOSE` directories): in FS mode, commits existing on-disk paths via
 * `FsStorageManager::commit()`; in memory mode, commits directories once their expected entry count
 * is met, calls `CapioFile::commitOnTermination()` on regular files, and closes them. Then closes
 * all remaining open descriptors of @p tid via handle_close(), unregisters the client via
 * `ClientManager::removeClient()`, and discards any partial `path_parts` chunks for @p tid.
 *
 * @param tid exiting client thread ID
 */
void handle_exit_group(int tid);

/**
 * @brief Handle `CAPIO_REQUEST_EXIT_GROUP`: process client thread/process termination.
 *
 * - **Wire format:** `"<tid>"`.
 * - **Mode:** Both variants. Delegates to handle_exit_group().
 * - **Behavior:** Commits `ON_TERMINATION` files, closes remaining descriptors, and tears down
 *   per-client shared-memory channels. Spawns no async waiter.
 * - **Reply:** None.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void exit_group_handler(const char *const str);

/* ---------------------------------------------------------------- getdents */

/**
 * @brief Serve a memory-variant `getdents`/`getdents64` request for directory descriptor @p fd.
 *
 * Replies `CAPIO_REPLY_BAD_DESCRIPTOR` if `(tid, fd)` is unknown; otherwise dispatches through
 * `serve_when_file_exists()` -> `CapioFile::getdents()`. May spawn an async waiter via
 * `after_home_is_known()` or a `CapioFileGuard`-backed waiter waiting for commit or more entries.
 *
 * @param tid client thread ID
 * @param fd open directory descriptor
 * @param count maximum byte length of serialized `linux_dirent64` entries requested
 */
void handle_getdents(int tid, int fd, long int count);

/**
 * @brief Handle `CAPIO_REQUEST_GETDENTS` and `CAPIO_REQUEST_GETDENTS64`: list directory entries.
 *
 * - **Wire format:** `"<tid> <fd> <count> [offset]"` (`offset` defaults to `0` and is used only by
 *   FS-variant descriptors; the server tracks memory-variant directory offsets itself).
 * - **Mode:** Both variants. Calls `FsStorageManager::list()` when
 *   `FsStorageManager::ownsDescriptor(pid, fd)` is true; otherwise calls handle_getdents().
 * - **Behavior:** May spawn an async waiter (`ThreadManager` / `CapioFileGuard`) until the
 *   directory exists, is committed, or has additional entries.
 * - **Reply:** Next offset on `response_buffer_<tid>` plus serialized `linux_dirent64` entries on
 *   `capio_read_tid_<tid>`, current offset at end of directory, `KERNEL_LISTS_MARKER` (FS variant
 *   delegating listing to the kernel), or `CAPIO_REPLY_BAD_DESCRIPTOR`.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void getdents_handler(const char *const str);

/* ---------------------------------------------------------------- handshake */

/**
 * @brief Check whether a client using @p variant must be refused due to a variant conflict.
 *
 * The first client reporting a non-zero variant fixes the workflow variant on this node; mixing
 * `libcapio_posix.so` (`CAPIO_VARIANT_MEMORY`) and `libcapio_posix_fs.so` (`CAPIO_VARIANT_FS`) in
 * the same workflow is not supported yet.
 * TODO: drop the refusal once the two variants work together in one workflow (#337)
 *
 * @param pid client process ID (used for diagnostic logging)
 * @param app_name client application name (used for diagnostic logging)
 * @param variant `CAPIO_VARIANT_MEMORY`, `CAPIO_VARIANT_FS`, or `0` if unspecified
 * @return `true` if @p variant conflicts with the workflow's established variant; `false` otherwise
 */
bool refuses_variant(const pid_t pid, const char *app_name, const char variant);

/**
 * @brief Validate an FS client's `CAPIO_DIR` against the server's streaming root directory.
 *
 * The server streams through a single real directory behind virtual `"/"`: the path configured via
 * `-r`/`capio.root`, or else the `CAPIO_DIR` of the first FS client (which initializes `fs_root()`
 * and starts the CAPIO-CL file system monitor there). Any client with a different or non-directory
 * `CAPIO_DIR` is refused.
 *
 * @param pid client process ID (used for diagnostic logging)
 * @param app_name client application name (used for diagnostic logging)
 * @param capio_dir real `CAPIO_DIR` path reported by the FS client
 * @return `true` if the client must be refused; `false` if accepted
 */
bool refuses_root(const pid_t pid, const char *app_name, const std::filesystem::path &capio_dir);

/**
 * @brief Handle `CAPIO_REQUEST_HANDSHAKE_NAMED`: register a new or `exec`ed client thread.
 *
 * - **Wire format:** `"<tid> <pid> <app_name> <wait> <variant>[ <capio_dir>]"` (`app_name` is a
 *   whitespace-free token of up to 1023 bytes; `capio_dir` is extracted via `request_text()` and is
 *   present for FS clients and empty for memory clients).
 * - **Mode:** Both variants. Validates variant consistency via refuses_variant() and, for FS
 *   clients, streaming root consistency via refuses_root(), then calls
 *   `ClientManager::registerClient()`.
 * - **Behavior:** When `wait != 0` and the client is accepted (a newly cloned/forked thread whose
 *   parent announces it with `CAPIO_REQUEST_CLONE`), `registerClient()` spawns a releasable
 *   `ThreadManager` waiter blocked on `CloneGate::wait(tid)` that sends reply `1` once
 *   `ClientManager::unlockClonedChild(tid)` runs.
 * - **Reply:** Always sends one `off64_t` reply: `1` on acceptance, `CAPIO_REPLY_VARIANT_REFUSED`
 *   on variant mismatch, or `CAPIO_REPLY_ROOT_REFUSED` on `CAPIO_DIR` mismatch/invalid root.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void handshake_named_handler(const char *const str);

/* ---------------------------------------------------------------- mkdir */

/**
 * @brief Handle `CAPIO_REQUEST_MKDIR`: create a directory in memory-variant storage.
 *
 * - **Wire format:** `"<tid> <mode> <pathname>"` (`pathname` reassembled via `request_text()`).
 * - **Mode:** Memory variant only (FS clients report directory creation via
 *   `CAPIO_REQUEST_CREATE_FS` with `fd = -1`).
 * - **Behavior:** Calls `StorageManager::createDirectory(tid, pathname)` and, on success (`0`),
 *   applies permission bits `mode` via `CapioFile::setAttributes()`. Spawns no async waiter.
 * - **Reply:** The `off64_t` status returned by `StorageManager::createDirectory()` (`0` on
 *   success, an error code, or `CAPIO_REPLY_EXCLUDED`).
 *
 * @param str NUL-terminated request argument text following the request code
 */
void mkdir_handler(const char *const str);

/* ---------------------------------------------------------------- open */

/**
 * @brief Ensure a `CapioFile` exists in `StorageManager`, bind `(tid, fd)`, and record creation.
 *
 * Looks up or creates the `CapioFile` at @p path, associates descriptor `(tid, fd)` with it at
 * @p offset, and when @p is_creat is `true` and `CapioFile::claimCreation(tid)` succeeds,
 * registers @p tid as a producer in `ClientManager` and sets permission bits @p mode.
 *
 * @param path virtual path of the file
 * @param tid client thread ID
 * @param fd client file descriptor
 * @param is_creat `true` if this open may create the file
 * @param offset initial descriptor offset
 * @param mode permission bits to apply on creation (or `CAPIO_ATTRIBUTE_UNCHANGED`)
 */
void update_file_metadata(const std::filesystem::path &path, int tid, int fd, bool is_creat,
                          off64_t offset,
                          mode_t mode = static_cast<mode_t>(CAPIO_ATTRIBUTE_UNCHANGED));

/**
 * @brief Serve a memory-variant `O_CREAT` open for `(tid, fd)` at @p path.
 *
 * Determines whether @p path already has a home (avoiding a blocking remote `lookup()` when
 * CAPIO-CL already identifies @p tid's app as a producer), updates file metadata and descriptor
 * state via update_file_metadata(), and replies `0`.
 *
 * @param tid client thread ID
 * @param fd client file descriptor
 * @param path virtual path of the file
 * @param mode permission bits of the file if created (or `CAPIO_ATTRIBUTE_UNCHANGED`)
 */
void handle_create(int tid, int fd, const std::filesystem::path &path,
                   mode_t mode = static_cast<mode_t>(CAPIO_ATTRIBUTE_UNCHANGED));

/**
 * @brief Serve a memory-variant `O_CREAT | O_EXCL` open for `(tid, fd)` at @p path.
 *
 * Replies `1` (`EEXIST`) if @p path already exists in `StorageManager` or `HomeNodeService`;
 * otherwise replies `0` and registers the newly created file via update_file_metadata().
 *
 * @param tid client thread ID
 * @param fd client file descriptor
 * @param path virtual path of the file
 * @param mode permission bits of the newly created file (or `CAPIO_ATTRIBUTE_UNCHANGED`)
 */
void handle_create_exclusive(int tid, int fd, const std::filesystem::path &path,
                             mode_t mode = static_cast<mode_t>(CAPIO_ATTRIBUTE_UNCHANGED));

/**
 * @brief Serve a memory-variant open of an existing file for `(tid, fd)` at @p path.
 *
 * If @p path has a known or remotely discovered home, binds `(tid, fd)` via update_file_metadata()
 * and replies `0`. If missing and @p tid is a producer of @p path, replies `1` (`ENOENT`) to avoid
 * self-deadlock. Otherwise spawns a releasable waiter via `after_home_is_known()` that binds the
 * descriptor and replies `0` once created (or replies `1` if released).
 *
 * @param tid client thread ID
 * @param fd client file descriptor
 * @param path virtual path of the file
 */
void handle_open(int tid, int fd, const std::filesystem::path &path);

/**
 * @brief Record producer ownership and notify FS storage for a created/writable FS-variant path.
 *
 * Skips registration if @p inherited is `true` and another client already produces @p path (so
 * inherited shell redirections like `prog > out` do not steal production), or if @p path is
 * excluded by CAPIO-CL.
 *
 * @param tid client thread ID
 * @param path normalized virtual path
 * @param inherited `true` for `CAPIO_FS_PRODUCED_IF_NO_PRODUCER`, `false` for `CAPIO_FS_PRODUCED`
 */
void handle_create_fs(const int tid, const std::filesystem::path &path, const bool inherited);

/**
 * @brief Wait if necessary before an FS-variant client opens @p path in the kernel.
 *
 * Replies `0` if @p path is excluded. Replies `1` immediately if the file already exists under
 * `fs_root()` or `!FsStorageManager::waitsForCreation(tid, path)`. Otherwise spawns a releasable
 * `ThreadManager::startReleasable()` waiter running `FsStorageManager::waitForCreation(path)` and
 * replying `1` on completion or release.
 *
 * @param tid client thread ID
 * @param path normalized virtual path
 */
void handle_open_fs(const int tid, const std::filesystem::path &path);

/**
 * @brief Handle `CAPIO_REQUEST_CREATE`: open or create a memory-backed file.
 *
 * - **Wire format:** `"<tid> <fd> <mode> <path>"` (`path` reassembled via `request_text()`).
 * - **Mode:** Memory variant only.
 * - **Behavior:** Replies `CAPIO_REPLY_EXCLUDED` if excluded; otherwise delegates to
 *   handle_create(). Spawns no async waiter.
 * - **Reply:** `0` on success, or `CAPIO_REPLY_EXCLUDED`.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void create_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_CREATE_EXCLUSIVE`: atomically create a memory-backed file
 * (`O_EXCL`).
 *
 * - **Wire format:** `"<tid> <fd> <mode> <path>"` (`path` reassembled via `request_text()`).
 * - **Mode:** Memory variant only.
 * - **Behavior:** Replies `CAPIO_REPLY_EXCLUDED` if excluded; otherwise delegates to
 *   handle_create_exclusive(). Spawns no async waiter.
 * - **Reply:** `0` if created, `1` if the file already exists (`EEXIST`), or
 * `CAPIO_REPLY_EXCLUDED`.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void create_exclusive_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_OPEN`: open an existing memory-backed file.
 *
 * - **Wire format:** `"<tid> <fd> <path>"` (`path` reassembled via `request_text()`).
 * - **Mode:** Memory variant only.
 * - **Behavior:** Replies `CAPIO_REPLY_EXCLUDED` if excluded; otherwise delegates to handle_open(),
 *   which may spawn a releasable `ThreadManager` waiter via `after_home_is_known()` until the file
 *   is created.
 * - **Reply:** `0` on success, `1` for `ENOENT` (producer opening missing file, or waiter
 * released), or `CAPIO_REPLY_EXCLUDED`.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void open_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_TRUNCATE`: empty (truncate to zero) a memory-backed descriptor.
 *
 * - **Wire format:** `"<tid> <fd>"`.
 * - **Mode:** Memory variant only.
 * - **Behavior:** Resolves `(tid, fd)` in `StorageManager`. Truncates locally via
 *   `CapioFile::truncate()` or forwards to the remote home via `CapioRemoteFile::truncate(tid)`.
 *   Spawns no local async waiter (remote truncates complete through `RemoteReplies`).
 * - **Reply:** `0` on success, `-1` if the descriptor or file is unknown, or
 *   `CAPIO_REPLY_SERVER_LOST` if a remote home disconnects.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void truncate_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_CREATE_FS`: register an FS-variant descriptor or file creation.
 *
 * - **Wire format:** `"<tid> <fd> <produced> <path>"` (`path` normalized via `fs_request_path()`).
 *   `fd` is `-1` when there is no descriptor (e.g., `mkdir`). `produced` is one of
 *   `CAPIO_FS_NOT_PRODUCED`, `CAPIO_FS_PRODUCED`, or `CAPIO_FS_PRODUCED_IF_NO_PRODUCER` (for a
 *   writable descriptor inherited across `exec`, which produces the file only if nobody else does
 *   so that `"prog > out"` does not take ownership from its producer).
 * - **Mode:** FS variant only.
 * - **Behavior:** Records `(pid, fd) -> path` in `FsStorageManager` when `fd >= 0`, and calls
 *   handle_create_fs() when `produced != CAPIO_FS_NOT_PRODUCED`. Spawns no async waiter.
 * - **Reply:** None.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void create_fs_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_OPEN_FS`: coordinate opening an existing file in FS mode.
 *
 * - **Wire format:** `"<tid> <path>"` (`path` normalized via `fs_request_path()`).
 * - **Mode:** FS variant only.
 * - **Behavior:** Delegates to handle_open_fs(), which may spawn a releasable `ThreadManager`
 *   waiter on `FsStorageManager::waitForCreation()`.
 * - **Reply:** `0` if excluded by CAPIO-CL; `1` once the client may proceed to the kernel `open()`
 *   (immediately, after creation, or when released).
 *
 * @param str NUL-terminated request argument text following the request code
 */
void open_fs_handler(const char *const str);

/* ---------------------------------------------------------------- read */

/**
 * @brief Complete a memory-variant local read after its asynchronous commit or data wait finishes.
 *
 * Re-resolves `(tid, fd)` in `StorageManager`, replies `CAPIO_REPLY_BAD_DESCRIPTOR` if the file or
 * descriptor vanished during the wait, and otherwise serves the read (zero-filling sparse holes).
 *
 * @param tid client thread ID
 * @param fd client file descriptor
 * @param process_offset starting byte offset captured when the read began
 * @param count requested byte count
 */
void handle_pending_read(int tid, int fd, long int process_offset, long int count);

/**
 * @brief Serve a memory-variant read against a locally hosted `CapioFile`.
 *
 * Serializes local reads via an internal mutex to keep descriptor offsets consistent. If the file
 * is neither committed nor produced by the caller (`!file_complete`):
 * - Non-firable (`update` mode) files acquire a `CapioFileGuard` and spawn a releasable
 *   `ThreadManager` waiter on `CapioFileGuard::waitForCommit()`.
 * - Firable (`no_update` mode) files whose sector at the current offset does not cover
 *   `[offset, offset + count)` acquire a `CapioFileGuard` and spawn a releasable waiter on
 *   `CapioFileGuard::waitForData(offset + count)`.
 *
 * Both waiters reset their `CapioFileGuard` before invoking handle_pending_read() (or replying
 * `process_offset` / EOF if released). Otherwise serves the read immediately, zero-filling holes.
 *
 * @param tid client thread ID
 * @param fd client file descriptor
 * @param count requested byte count
 * @param is_prod `true` if @p tid (or its application) produces the file
 */
void handle_local_read(int tid, int fd, off64_t count, bool is_prod);

/**
 * @brief Dispatch a memory-variant read request for `(tid, fd)`.
 *
 * Replies `CAPIO_REPLY_BAD_DESCRIPTOR` if `(tid, fd)` is not registered; otherwise invokes
 * `serve_when_file_exists()` -> `CapioFile::serve(tid, fd, count, prod)`, which serves locally via
 * handle_local_read() or fetches the range from the remote home node.
 *
 * @param tid client thread ID
 * @param fd client file descriptor
 * @param count requested byte count
 */
void handle_read(int tid, int fd, off64_t count);

/**
 * @brief Handle `CAPIO_REQUEST_READ`: read a byte range from a memory-backed file.
 *
 * - **Wire format:** `"<tid> <fd> <count>"`.
 * - **Mode:** Memory variant only.
 * - **Behavior:** Delegates to handle_read(). May spawn an async waiter via
 *   `after_home_is_known()` or a releasable `ThreadManager` waiter holding a `CapioFileGuard` via
 *   handle_local_read().
 * - **Reply:** Updated offset `read_end` on `response_buffer_<tid>` followed by
 *   `read_end - offset` bytes on `capio_read_tid_<tid>`, current `offset` at EOF or when released,
 *   `CAPIO_REPLY_BAD_DESCRIPTOR` if the descriptor/file is gone, or `CAPIO_REPLY_SERVER_LOST` on
 *   remote home disconnect.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void read_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_READ_FS`: wait until an FS-variant file has readable bytes on disk.
 *
 * - **Wire format:** `"<tid> <fd> <end_of_read>"`. The client sends only the descriptor; the server
 *   looks up its path from what was recorded at open time in `FsStorageManager`.
 * - **Mode:** FS variant only.
 * - **Behavior:** Replies `-1` when the client will never need to wait for this descriptor
 *   (unknown descriptor, directory, excluded by CAPIO-CL, or caller is a producer). Otherwise
 * checks `FsStorageManager::readable(path, end_of_read)` and, if not yet readable, spawns a
 * releasable `ThreadManager` waiter running `FsStorageManager::waitForData(path, end_of_read)`.
 * - **Reply:** `-1` (stop asking for this descriptor), readable byte limit from `FsStorageManager`,
 *   or `0` when released (client reads what is on disk now and asks again on the next read).
 *
 * @param str NUL-terminated request argument text following the request code
 */
void read_fs_handler(const char *const str);

/* ---------------------------------------------------------------- rename */

/**
 * @brief Rename a memory-variant file or directory from @p oldpath to @p newpath.
 *
 * Resolves @p oldpath in `StorageManager` and delegates to `CapioFile::rename(tid, newpath)` (local
 * or remote home); replies `1` if no server holds @p oldpath.
 *
 * @param tid client thread ID
 * @param oldpath existing virtual path
 * @param newpath destination virtual path, or empty path when the file leaves `CAPIO_DIR`
 */
void handle_rename(int tid, const std::filesystem::path &oldpath,
                   const std::filesystem::path &newpath);

/**
 * @brief Handle a memory-variant file renamed out of `CAPIO_DIR`.
 *
 * Invokes handle_rename() with an empty destination path so the file's virtual name leaves the
 * server while the underlying `CapioFile` remains accessible to already-open descriptors under an
 * internal key that no virtual path can name (all virtual paths start with `"/"`), matching an
 * unlinked-while-open file.
 * TODO: write the file to its new name on the file system (#343)
 *
 * @param tid client thread ID
 * @param oldpath virtual path leaving `CAPIO_DIR`
 */
void handle_leave(int tid, const std::filesystem::path &oldpath);

/**
 * @brief Handle `CAPIO_REQUEST_RENAME`: rename a memory-backed file or directory.
 *
 * - **Wire format:** `"<tid> <old_size> <old_path><new_path>"` (combined path text reassembled via
 *   `request_text()`). The two names are concatenated with no separator because paths may contain
 *   any character: the first `old_size` bytes are `old_path` and the rest is `new_path`. An empty
 *   `new_path` means the file left `CAPIO_DIR` (handle_leave()).
 * - **Mode:** Memory variant only.
 * - **Behavior:** Delegates to handle_leave() or handle_rename(). Spawns no local async waiter
 *   (remote renames complete via `RemoteReplies`).
 * - **Reply:** `0` on success, `1` if no server holds `old_path`, or an error /
 *   `CAPIO_REPLY_SERVER_LOST` status from `CapioFile::rename()`.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void rename_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_RENAME_FS`: update FS-variant tracking after a kernel rename.
 *
 * - **Wire format:** `"<tid> <old_in> <new_in> <old_size> <old_path><new_path>"` (combined path
 *   text reassembled via `request_text()` and each half normalized with `fs_normal_path()`).
 *   `old_in` and `new_in` are `1` if the corresponding name lies inside `CAPIO_DIR` (`0`
 *   otherwise), and `old_path` occupies the first `old_size` bytes immediately followed by
 *   `new_path`.
 * - **Mode:** FS variant only. Sent after the kernel has completed the rename.
 * - **Behavior:** Moves all server state for the file to the new name via
 *   `FsStorageManager::rename()` and applies the destination's commit rule (enabling patterns such
 *   as write `f.tmp`, close it, rename it to `f`). Spawns no async waiter.
 * - **Reply:** None.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void rename_fs_handler(const char *const str);

/* ---------------------------------------------------------------- rmdir */

/**
 * @brief Handle `CAPIO_REQUEST_RMDIR`: remove an empty directory from memory-variant storage.
 *
 * - **Wire format:** `"<tid> <pathname>"` (`pathname` reassembled via `request_text()`).
 * - **Mode:** Memory variant only.
 * - **Behavior:** Replies `CAPIO_REPLY_EXCLUDED` if excluded, or `2` if `StorageManager::resolve()`
 *   finds no server holding the directory. Otherwise removes it from `StorageManager`, removes its
 *   entry from its parent directory, and unregisters it in `HomeNodeService`. Spawns no async
 *   waiter.
 * - **Reply:** `CAPIO_REPLY_EXCLUDED` if excluded, `2` if no server holds the directory, or the
 *   result of `HomeNodeService::remove()` (`0` on success).
 *
 * @param str NUL-terminated request argument text following the request code
 */
void rmdir_handler(const char *const str);

/* ---------------------------------------------------------------- seek */

/**
 * @brief Set the server-side file offset of `(tid, fd)` to @p offset and reply with @p offset.
 * @param tid client thread ID
 * @param fd client file descriptor
 * @param offset new absolute byte offset
 */
void handle_lseek(int tid, int fd, off64_t offset);

/**
 * @brief Locate the next data byte at or after @p offset for `(tid, fd)` (`SEEK_DATA`).
 *
 * Updates the descriptor's offset in `StorageManager` when a data offset (`>= 0`) is found and
 * replies with that offset (or `-1` if no data exists at or beyond @p offset).
 *
 * @param tid client thread ID
 * @param fd client file descriptor
 * @param offset starting byte offset to search from
 */
void handle_seek_data(int tid, int fd, off64_t offset);

/**
 * @brief Serve `SEEK_END` for `(tid, fd)` by replying with the file's `struct stat`.
 *
 * Delegates to reply_stat() so the client obtains the committed file size, waiting for file
 * creation or commit if required.
 *
 * @param tid client thread ID
 * @param fd client file descriptor
 */
void handle_seek_end(int tid, int fd);

/**
 * @brief Locate the next sparse hole at or after @p offset for `(tid, fd)` (`SEEK_HOLE`).
 *
 * Updates the descriptor's offset in `StorageManager` when a hole/EOF offset (`>= 0`) is found
 * and replies with that offset (or `-1` if @p offset is beyond EOF).
 *
 * @param tid client thread ID
 * @param fd client file descriptor
 * @param offset starting byte offset to search from
 */
void handle_seek_hole(int tid, int fd, off64_t offset);

/**
 * @brief Handle `CAPIO_REQUEST_SEEK`: update the file offset of a memory-backed descriptor.
 *
 * - **Wire format:** `"<tid> <fd> <offset>"`.
 * - **Mode:** Memory variant only.
 * - **Behavior:** Delegates to handle_lseek(). Spawns no async waiter.
 * - **Reply:** The new `offset` (`off64_t`).
 *
 * @param str NUL-terminated request argument text following the request code
 */
void lseek_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_SEEK_DATA`: seek to the next non-hole data offset (`SEEK_DATA`).
 *
 * - **Wire format:** `"<tid> <fd> <offset>"`.
 * - **Mode:** Memory variant only.
 * - **Behavior:** Delegates to handle_seek_data(). Spawns no async waiter.
 * - **Reply:** Next data offset (`>= 0`), or `-1` (`ENXIO`) if none exists.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void seek_data_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_SEEK_END`: obtain committed file size for `SEEK_END`.
 *
 * - **Wire format:** `"<tid> <fd>"`.
 * - **Mode:** Memory variant only.
 * - **Behavior:** Delegates to handle_seek_end() -> reply_stat(). May spawn an async waiter via
 *   `after_home_is_known()` or `CapioFile::stat()` (`CapioFileGuard`) until the file is committed.
 * - **Reply:** `struct stat` reply carrying `st_size` (or `st_size == -1` if missing/released).
 *
 * @param str NUL-terminated request argument text following the request code
 */
void seek_end_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_SEEK_HOLE`: seek to the next sparse hole or EOF (`SEEK_HOLE`).
 *
 * - **Wire format:** `"<tid> <fd> <offset>"`.
 * - **Mode:** Memory variant only.
 * - **Behavior:** Delegates to handle_seek_hole(). Spawns no async waiter.
 * - **Reply:** Next hole/EOF offset (`>= 0`), or `-1` (`ENXIO`) if `offset` is beyond EOF.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void seek_hole_handler(const char *const str);

/* ---------------------------------------------------------------- stat */

/**
 * @brief Send a memory-variant `struct stat` reply for @p path to client @p tid.
 *
 * If no home node is known or discovered via `HomeNodeService::lookup(path)`:
 * - Sends `send_no_stat(tid, -1)` immediately if @p tid's app is a CAPIO-CL producer of @p path.
 * - Otherwise spawns a releasable waiter via `after_home_is_known()` ("its commit") calling
 *   `CapioFile::stat(tid)` once created (or `send_no_stat(tid, -1)` if released).
 *
 * Once a home is known, ensures a `CapioFile` exists in `StorageManager` and calls
 * `CapioFile::stat(tid)`, which may wait for commit (via `CapioFileGuard`) or query a remote home.
 *
 * @param tid client thread ID
 * @param path virtual path to stat
 */
void reply_stat(int tid, const std::filesystem::path &path);

/**
 * @brief Handle `CAPIO_REQUEST_FSTAT`: query `struct stat` metadata for an open memory descriptor.
 *
 * - **Wire format:** `"<tid> <fd>"`.
 * - **Mode:** Memory variant only.
 * - **Behavior:** Looks up the path for `(tid, fd)` in `StorageManager` and calls reply_stat().
 *   May spawn an async waiter via `after_home_is_known()` or `CapioFile::stat()`.
 * - **Reply:** `struct stat` on `response_buffer_<tid>` (`st_size == -1` if missing/released, or
 *   `CAPIO_REPLY_SERVER_LOST` on remote home disconnect).
 *
 * @param str NUL-terminated request argument text following the request code
 */
void fstat_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_STAT`: query `struct stat` metadata by virtual path.
 *
 * - **Wire format:** `"<tid> <path>"` (`path` reassembled via `request_text()`).
 * - **Mode:** Memory variant only.
 * - **Behavior:** Sends `send_no_stat(tid, CAPIO_REPLY_EXCLUDED)` if excluded; otherwise delegates
 *   to reply_stat(). May spawn an async waiter via `after_home_is_known()` or `CapioFile::stat()`.
 * - **Reply:** `struct stat` on `response_buffer_<tid>` (`st_size == CAPIO_REPLY_EXCLUDED` if
 *   excluded, `st_size == -1` if missing/released, or populated metadata fields).
 *
 * @param str NUL-terminated request argument text following the request code
 */
void stat_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_SETATTR`: update mode, UID, or GID of a memory-backed file.
 *
 * - **Wire format:** `"<tid> <fd> <mode> <uid> <gid>[ <path>]"` (`path` reassembled via
 *   `request_text()`). Targets the open file of `fd` when `fd >= 0`, or `path` when `fd == -1`.
 *   Any attribute set to `CAPIO_ATTRIBUTE_UNCHANGED` is left untouched.
 * - **Mode:** Memory variant only (`chmod`, `fchmod`, `chown`, `fchown`).
 * - **Behavior:** Checks exclusion when `fd < 0`, resolves the `CapioFile` (verifying existence via
 *   `HomeNodeService` for path-based calls), and applies `CapioFile::setAttributes()` (forwarding
 *   to a remote home if needed). Spawns no async waiter.
 * - **Reply:** `0` on success, `-1` if no such file/descriptor, or `CAPIO_REPLY_EXCLUDED`.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void setattr_handler(const char *const str);

/**
 * @brief Handle `CAPIO_REQUEST_CONSENT`: wait for FS-variant visibility/commit before metadata
 * calls.
 *
 * - **Wire format:** `"<tid> <path>"` (`path` normalized via `fs_request_path()`).
 * - **Mode:** FS variant only (`stat`, `access`, `chdir`).
 * - **Behavior:** Waits for `path` to exist on disk (as `open_fs_handler()` does) and then, for a
 *   declared path in `update` mode (or an `ON_N_FILES` directory), for its commit. Returns
 *   immediately when the path is missing without a waiter, excluded, produced by `tid`, undeclared,
 *   a non-`ON_N_FILES` directory, or firable (`no_update`); otherwise spawns a releasable
 *   `ThreadManager` waiter running `FsStorageManager::waitForConsent(path)`.
 * - **Reply:** `1` if consent holds from now on (so the client can cache it), or `0` if it holds
 *   only for this call (path missing, undeclared, non-`ON_N_FILES` directory, or waiter released).
 *
 * @param str NUL-terminated request argument text following the request code
 */
void consent_handler(const char *const str);

/* ---------------------------------------------------------------- unlink */

/**
 * @brief Handle `CAPIO_REQUEST_UNLINK`: remove a file from memory-variant storage.
 *
 * - **Wire format:** `"<tid> <path>"` (`path` reassembled via `request_text()`).
 * - **Mode:** Memory variant only.
 * - **Behavior:** Replies `CAPIO_REPLY_EXCLUDED` if excluded. Resolves `path` in `StorageManager`
 *   and calls `CapioFile::unlink(tid)` (local or remote home), or replies `-1` if no server holds
 *   it. Spawns no local async waiter (remote unlinks complete via `RemoteReplies`).
 * - **Reply:** `0` on success, `-1` if no server holds the file, `CAPIO_REPLY_EXCLUDED` if
 *   excluded, or `CAPIO_REPLY_SERVER_LOST` on remote home disconnect.
 *
 * @param str NUL-terminated request argument text following the request code
 */
void unlink_handler(const char *const str);

/* ---------------------------------------------------------------- write */

/**
 * @brief Handle `CAPIO_REQUEST_WRITE`: ingest written bytes from a client's SPSC write queue.
 *
 * - **Wire format:** `"<tid> <fd> <count>"`.
 * - **Mode:** Memory variant only.
 * - **Behavior:** Reads `count` payload bytes from `capio_write_tid_<tid>` into the `CapioFile` at
 *   the descriptor's current offset, publishes `[offset, offset + count)` via
 *   `register_written_data()` (registering `tid` as producer, claiming creation on first write,
 *   waking data waiters, and forwarding to a remote home if needed), and advances the descriptor
 *   offset to `offset + count`. Spawns no async waiter.
 * - **Reply:** None (flow-controlled by the client's SPSC write queue).
 *
 * @param str NUL-terminated request argument text following the request code
 */
void write_handler(const char *const str);

#endif // CAPIO_SERVER_HANDLERS_HPP
