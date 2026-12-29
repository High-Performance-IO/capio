#ifndef CAPIO_STORAGE_MANAGER_HPP
#define CAPIO_STORAGE_MANAGER_HPP
#include <filesystem>
#include <mutex>
#include <optional>

#include "capio_file.hpp"
#include "capio_file_guard.hpp"
#include "utils/shared_mutex.hpp"

#include <unordered_map>
#include <vector>

/**
 * @brief Manages the in-memory storage of files and their associated
 * file descriptors across multiple threads.
 *
 * The StorageService acts as the central repository for all managed files,
 * storing CapioFile objects indexed by their path, and maintaining a mapping
 * of thread IDs (TIDs) and file descriptors (FDs) to the actual file objects
 * and their respective offsets.
 */
class StorageManager {
    /**
     * @brief Mutex to protect access to _storage internal data structure.
     */
    mutable std::shared_mutex _mutex_storage;

    /**
     * @brief Mutex to protect access to _opened_fd_map internal data structure.
     */
    mutable std::shared_mutex _mutex_opened_fd_map;

    /**
     * @brief Mutex held while a directory listing is changed: both the client requests and the
     * requests of other servers add and remove entries.
     */
    std::mutex _mutex_directories;

    /**
     * @brief The core storage map. Stores CapioFile objects, indexed by their
     * absolute file path (as a string).
     */
    std::unordered_map<std::string, CapioFile> _storage;

    /**
     * @brief Structure representing a single file descriptor entry for a specific thread.
     */
    struct ThreadFileDescriptor {
        CapioFile *_pointer;              /// Pointer to the actual stored file in _storage.
        std::shared_ptr<off64_t> _offset; /// Thread file offset for a given file descriptor
        std::filesystem::path _path;      /// The path of the opened file.
    };

    /**
     * @brief Map that stores the association between file descriptors and CapioFiles for each
     * thread ID. Indexed by: `[thread_id][file_descriptor]`
     */
    mutable std::unordered_map<pid_t, std::unordered_map<int, ThreadFileDescriptor>> _opened_fd_map;

    /**
     * Enum with the kind of entry that is being used.
     * REGULAR_ENTRY = Any kind of entry, like files or directories
     * DOT_ENTRY     = The dot entry of the directory content
     * DOT_DOT_ENTRY = The reference to the parent directory
     */
    typedef enum { REGULAR_ENTRY = 0, DOT_ENTRY = 1, DOT_DOT_ENTRY = 2 } ManagerDirEntryType;

    /**
     * @brief Adds a new directory entry (a file or a directory) to the directory's data buffer.
     *
     * This function manually constructs a `linux_dirent64` structure and appends it
     * to the `CapioFile` object representing the directory, unless the directory already lists
     * the name: a file has one entry, however many producers register it. Handled types of entries
     * are dictated accordingly to what the ManagerDirEntryType type allows.
     *
     * @param tid The ID of the thread performing the operation.
     * @param file_path The path of the file/directory being added as an entry.
     * @param dir The path of the directory file where the entry is being added.
     * @param type The type of the entry
     */
    void addDirectoryEntry(int tid, const std::filesystem::path &file_path, const std::string &dir,
                           ManagerDirEntryType type);

    /**
     * Private method to remove file descriptor from a tid without acquiring a lock
     * @param tid
     * @param fd
     */
    void _removeFromTid(pid_t tid, int fd);

    /**
     * Add a new file descriptor to the map of opened file descriptors for threads without obtaining
     * a lock
     * @param tid The thread ID.
     * @param fd The file descriptor number.
     * @param path The path of the file being opened.
     * @param offset The initial file offset (typically 0).
     */
    void _addNewFdToMap(pid_t tid, int fd, const std::filesystem::path &path, off64_t offset);

    /**
     * Register a new file descriptor within the CapioFile object
     * @param tid The thread ID.
     * @param fd The file descriptor number.
     * @param path The path of the file being opened.
     * @param register_open Whether this operation should also call open() on the CapioFile
     * instance. defaults to true
     * TODO: support flag CLONE_FILES which will directly affect the behaviour of
     *       register_open.
     */
    void _addNewFdToStorage(pid_t tid, int fd, const std::filesystem::path &path,
                            bool register_open);

    /// @brief What addFile() and addDirectory() share: add a CapioFile, unless @p path has one
    CapioFile &_add(const std::filesystem::path &path, bool is_dir, size_t init_size);

  public:
    /// @brief Create the server storage manager.
    static void make();

    /**
     * @brief Constructs a new StorageService instance.
     *
     * Initializes the server and logs its completion.
     */
    StorageManager();

    /**
     * @brief Destroys the StorageService instance.
     *
     * Iterates through all open file descriptors and removes them, ensuring
     * proper cleanup of resources before destruction.
     */
    ~StorageManager();

    /**
     * @brief Retrieves a reference to a CapioFile object from storage.
     *
     * @param path The path of the file to retrieve.
     * @return An `std::optional` containing an `std::reference_wrapper<CapioFile>`
     * if the file exists, or an empty optional otherwise.
     */
    std::optional<std::reference_wrapper<CapioFile>>
    tryGet(const std::filesystem::path &path) const;

    /**
     * @brief Create an RAII guard for an asynchronous file wait
     * @param path virtual path of the file
     * @return a guard for the file, or an empty optional if the path is absent
     *
     * This file-lifetime guard is separate from a ThreadManager waiter thread. It keeps the file
     * and its synchronization state alive after the storage lock is released. Reset it immediately
     * after the wait, before another storage lookup or a client/server answer. A raw CapioFile
     * reference must not be used after reset; resolve the path again.
     */
    [[nodiscard]] std::optional<CapioFileGuard>
    createFileGuard(const std::filesystem::path &path) const;

    /// @brief A key no virtual path can name (they all start with "/"), for a file that lost its
    /// name but may still be open
    static std::string namelessKey();

    /**
     * @brief The file at @p path, wherever it is held: the one stored here, or, if some server
     * holds it, an empty one that stands for it, which forwards what is done to the home.
     *
     * @param path The path of the file.
     * @param ask_servers Whether to ask the other servers if none is known to hold the file.
     * @return The file, or nothing if no server is known to hold it.
     */
    std::optional<std::reference_wrapper<CapioFile>> resolve(const std::filesystem::path &path,
                                                             bool ask_servers = true);

    /**
     * @brief Retrieves a reference to a CapioFile object from storage.
     *
     * This method searches for the file associated with the given path in the
     * internal storage map, accessing it under a lock.
     *
     * @param path The path of the file to retrieve.
     * @return A direct reference to the associated CapioFile object.
     * @throws std::runtime_error If the file associated with the path is not present in storage.
     */
    CapioFile &get(const std::filesystem::path &path) const;

    /**
     * @brief Retrieves a reference to a CapioFile object from storage.
     *
     * This method searches for the file associated with the given thread id and file descriptor
     * @param pid Thread id of the calling process
     * @param fd File descriptor of the file associated
     * @throws std::runtime_error If the file associated with the thread id and pid is not found
     * @return reference to CapioFile instance
     */
    CapioFile &get(pid_t pid, int fd) const;

    /**
     * @brief Gets the path associated with a specific file descriptor and thread ID.
     *
     * @param tid The thread ID.
     * @param fd The file descriptor.
     * @return A constant reference to the file path, empty if the thread has no such descriptor.
     */
    const std::filesystem::path &getPath(int tid, int fd) const;

    /**
     * @brief Retrieves a list of all file descriptors opened by a specific thread.
     *
     * @param tid The thread ID.
     * @return A vector of file descriptors (integers).
     */
    std::vector<int> getFileDescriptors(pid_t tid) const;

    /**
     * @brief Retrieves a map of all open file descriptors across all tracked threads.
     *
     * @return An unordered map where keys are thread IDs and values are vectors
     * of file descriptors opened by that thread.
     */
    std::unordered_map<pid_t, std::vector<int>> getFileDescriptors() const;

    /**
     * @brief Sets the file offset (seek position) for an opened file descriptor.
     *
     * @param tid The thread ID.
     * @param fd The file descriptor.
     * @param offset The new file offset.
     * @return The updated file offset.
     */
    off64_t setFileOffset(pid_t tid, int fd, off64_t offset) const;

    /**
     * @brief Gets the current file offset (seek position) for an opened file descriptor.
     *
     * @param tid The thread ID.
     * @param fd The file descriptor.
     * @return The current file offset.
     */
    off64_t getFileOffset(pid_t tid, int fd) const;

    /**
     * @brief Renames a file by updating its path in both the main storage map and
     * all associated file descriptor maps.
     *
     * @param oldpath The current path of the file.
     * @param newpath The new path for the file.
     */
    void rename(const std::filesystem::path &oldpath, const std::filesystem::path &newpath);

    /**
     * @brief Adds a new CapioFile for a regular file to the storage map, unless @p path already
     * has one.
     *
     * @param path The path of the file to add.
     * @param init_size The initial size of the file buffer.
     * @return A reference to the newly created or existing CapioFile object.
     */
    CapioFile &addFile(const std::filesystem::path &path, size_t init_size);

    /**
     * @brief Adds a new CapioFile for a regular file to the storage map, unless @p path already
     * has one, with the initial size of @p path (see initialFileSize()).
     *
     * @param path The path of the file to add.
     * @return A reference to the newly created or existing CapioFile object.
     */
    CapioFile &addFile(const std::filesystem::path &path);

    /**
     * @brief Adds a new CapioFile for a directory to the storage map, unless @p path already has
     * one. Unlike createDirectory(), it neither writes the "." and ".." entries nor registers the
     * directory in its parent.
     *
     * @param path The path of the directory to add.
     * @return A reference to the newly created or existing CapioFile object.
     */
    CapioFile &addDirectory(const std::filesystem::path &path);

    /**
     * @brief The initial size of the buffer of the regular file @p path, read from CAPIO-CL
     * (storage.initial_size, defaulting to 4 GiB).
     *
     * @param path The path of the file.
     * @return The initial size of the buffer, in bytes.
     */
    static size_t initialFileSize(const std::filesystem::path &path);

    /**
     * @brief Duplicates an existing file descriptor, similar to the `dup` system call.
     *
     * The new file descriptor shares the same open file description, including the
     * file offset, with the old descriptor.
     *
     * @param tid The thread ID.
     * @param old_fd The file descriptor to duplicate.
     * @param new_fd The new file descriptor number.
     */
    void dup(pid_t tid, int old_fd, int new_fd);

    /**
     * @brief Clones all opened file descriptors from a parent thread to a child thread.
     *
     * Typically used to handle `fork` or `clone` operations where the child process
     * inherits the parent's file descriptors.
     *
     * @param parent_tid The thread ID of the parent.
     * @param child_tid The thread ID of the child.
     */
    void clone(pid_t parent_tid, pid_t child_tid);

    /**
     * @brief Retrieves a list of all file paths currently managed by the service.
     *
     * @return A vector of `std::filesystem::path` objects.
     */
    std::vector<std::filesystem::path> getPaths() const;

    /// @brief What a file is now
    struct FileInfo {
        std::string path;                      ///< its path in CAPIO_DIR
        bool directory;                        ///< whether it is a directory
        bool committed;                        ///< whether it is committed
        off64_t size;                          ///< its logical size
        off64_t stored;                        ///< how many of its bytes this server holds
        std::vector<std::pair<int, int>> open; ///< the (tid, fd) that have it open
    };

    /**
     * @brief Describe the files held. It waits for no transfer, so that it delays no client.
     * @param prefix only the files whose path starts with it
     * @param limit the most files described
     * @return the first files by path, and whether there are more
     */
    std::pair<std::vector<FileInfo>, bool> files(const std::string &prefix, size_t limit) const;

    /// @brief Some bytes of a file
    struct FileBytes {
        off64_t size;                                        ///< the logical size of the file
        std::vector<std::pair<off64_t, std::string>> pieces; ///< its bytes, by offset
    };

    /**
     * @brief Copy the bytes of a file that are here now. It waits for no transfer.
     * @param path the path of the file
     * @param offset the first byte
     * @param count the number of bytes
     * @return the bytes, or nothing if this server does not hold the file
     * @throws std::runtime_error If @p path is a directory.
     */
    std::optional<FileBytes> peek(const std::string &path, off64_t offset, off64_t count) const;

    /**
     * @brief Removes a file from the storage map.
     *
     * Also, closes all associated file descriptors before removing the file.
     *
     * @param path The path of the file to remove.
     */
    void remove(const std::filesystem::path &path);

    /**
     * @brief Removes a single file descriptor for a given thread.
     *
     * Decrements the reference count on the CapioFile object.
     *
     * @param tid The thread ID.
     * @param fd The file descriptor to remove.
     */
    void removeFromTid(pid_t tid, int fd);

    /**
     * @brief Adds a new file descriptor entry for a thread, linking it to a CapioFile object.
     *
     * This function is used when a file is opened. It creates a new `ThreadFileDescriptor`
     * entry and updates the `CapioFile`'s open count.
     *
     * @param tid The thread ID.
     * @param fd The file descriptor number.
     * @param path The path of the file being opened.
     * @param offset The initial file offset (typically 0).
     */
    void addFileToTid(pid_t tid, int fd, const std::filesystem::path &path, off64_t offset);

    /**
     * @brief Creates a new directory in the storage service.
     *
     * This function handles the special initial setup for directories, including
     * creating the "." and ".." entries and the entry in the parent directory.
     *
     * @param tid The thread ID performing the operation.
     * @param path The path of the directory to add.
     * @return `0` if the directory was added/updated, `1` if it already exists and no action was
     * taken.
     */
    off64_t createDirectory(pid_t tid, const std::filesystem::path &path);

    /**
     * @brief Updates the parent directory to include an entry for a new file/directory.
     *
     * This is called when a new file or directory is created to ensure the parent
     * directory's content reflects the new entry. Calling it again for the same file adds nothing.
     * When another server is the home of the parent directory, this server keeps a stand-in for
     * it, which never becomes its home and holds no entries, and asks the home to add the entry:
     * listings, served by the home, stay one. The root is held by every server, so an entry in it
     * goes to all of them.
     *
     * @param tid The thread ID.
     * @param file_path The path of the file/directory whose entry is being added to the parent.
     */
    void updateDirectory(pid_t tid, const std::filesystem::path &file_path);

    /**
     * @brief Removes the entry of @p file_path from its parent directory's listing, once the file
     * or directory has been removed: here, or at the home of the parent directory if it is another
     * server.
     */
    void removeFromDirectory(const std::filesystem::path &file_path);

    /**
     * @brief Removes the entry of @p file_path from the listing of its parent directory held by
     * this server, if it holds one, and tells nobody. This is what a server does when another one
     * says that the file is gone (CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE, or a location
     * forget), unlike removeFromDirectory(), which tells the others.
     *
     * @param file_path The path of the file/directory whose entry is being removed.
     */
    void removeLocalDirectoryEntry(const std::filesystem::path &file_path);

    /**
     * @brief Adds to its parent directory, of which this server is the home, the entry of a file
     * another server created (a CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD). Ignored if this server
     * does not hold the directory.
     *
     * @param file_path The path of the file/directory whose entry is being added to the parent.
     */
    void addRemoteDirectoryEntry(const std::filesystem::path &file_path);
};

#endif // CAPIO_STORAGE_MANAGER_HPP
