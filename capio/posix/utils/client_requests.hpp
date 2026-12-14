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
 * The requests of a thread to the server, with the queue they are sent on, which all threads share,
 * and the queue of the answers to this one. It has a member for each request. A request carries the
 * id of the thread the object belongs to.
 *
 * A thread makes its object before it sends anything, and reaches it through client_requests.
 */
class ClientRequests {
    const long _tid; ///< the thread the requests are of

    /**
     * Format a request and send it: "<code> <tid>", followed by the text of @p format. Every
     * request is sent by this member.
     *
     * @param code the request
     * @param format the arguments of the request, as for printf, starting with a space
     */
    void send(const int code, const char *format, ...) __attribute__((format(printf, 3, 4)));

    /**
     * Send a request that carries a path (open, stat, mkdir, rename, ...), in either variant.
     *
     * The request is "<code> <tid> <arguments><path>". The path goes last, so the server can read
     * everything after the arguments as the path, spaces included.
     *
     * A request is only CAPIO_REQ_MAX_SIZE (256) bytes long, and a path can be longer. In that case
     * the beginning of the path is sent first, split into as many CAPIO_REQUEST_PATH_PART requests
     * as needed, and the request itself carries only the end of the path. The server stores the
     * parts it receives from each thread and glues them back together when the request arrives.
     * Each part holds what is left of the 256 bytes after "<code> <tid> ", about 240 bytes. For
     * example, a 600-byte path for an open becomes three requests:
     *
     * @code
     *   PATH_PART <tid> <first ~244 bytes of the path>
     *   PATH_PART <tid> <next ~244 bytes>
     *   OPEN      <tid> <fd> <the last ~112 bytes>
     * @endcode
     *
     * Requests on an open file do not need this: they send the descriptor, and the server already
     * knows which path it belongs to.
     *
     * @param code the request
     * @param arguments the arguments before the path, ending with a space
     * @param path the path
     */
    void pathRequest(const int code, const std::string &arguments, const std::string_view path);

    /**
     * @return the answer of the server to a stat
     */
    struct stat readStat();

  protected:
    // the unit tests read the requests, and write the answers of the server
    CircularBuffer<off_t> _responses; ///< the answers of the server
    CircularBuffer<char> _requests;   ///< the requests to the server

  public:
    /**
     * Open the queues of a thread.
     * Points client_requests to the object.
     *
     * @param tid the thread, which the queue of the answers is for
     */
    explicit ClientRequests(const long tid);

    ClientRequests(const ClientRequests &)            = delete;
    ClientRequests &operator=(const ClientRequests &) = delete;

    /**
     * Destroy the queues, and clear client_requests if it is on this object.
     */
    ~ClientRequests();

    /**
     * Ask whether there is a file at @p path.
     *
     * @param path the file
     * @return 0 if there is, -1 if not, or CAPIO_REPLY_EXCLUDED
     */
    off64_t access(const std::filesystem::path &path);

    /**
     * Tell the server that the thread has cloned a child.
     *
     * @param child_tid the id of the child
     */
    void clone(const long child_tid);

    /**
     * Tell the server that the thread closed a descriptor.
     *
     * @param fd the descriptor
     * @param error FS variant: what the close failed with, 0 if it worked
     */
    void close(const int fd, const long error = 0);

    /**
     * Memory variant: rename a file.
     *
     * @param old_path the name of the file
     * @param newpath its new name
     * @param new_is_capio whether the new name is in CAPIO_DIR
     * @return 0, or 1 if the server does not have the file
     */
    off64_t rename(const std::filesystem::path &old_path, const std::filesystem::path &newpath,
                   const bool new_is_capio);

    /**
     * FS variant: tell the server that a file was renamed. There is no reply.
     *
     * @param old_path the name of the file
     * @param old_is_capio whether it was in CAPIO_DIR
     * @param new_path its new name
     * @param new_is_capio whether it is in CAPIO_DIR
     */
    void renameFs(const std::filesystem::path &old_path, const bool old_is_capio,
                  const std::filesystem::path &new_path, const bool new_is_capio);

    /**
     * Memory variant: tell the server that a file was created.
     *
     * @param fd the descriptor open on it
     * @param path the file
     * @param mode its permissions, if this creates it
     * @return the answer of the server
     */
    off64_t create(const int fd, const std::filesystem::path &path,
                   const mode_t mode = CAPIO_ATTRIBUTE_UNCHANGED);

    /**
     * FS variant: tell the server that the thread got a descriptor of a file, or created it. There
     * is no reply.
     *
     * @param path the file
     * @param fd the descriptor, -1 if none (mkdir)
     * @param produced whether that makes the thread a producer of the file: a CAPIO_FS_* value
     */
    void createFs(const std::filesystem::path &path, const int fd, const int produced);

    /**
     * Memory variant: create a file that must not exist (O_EXCL).
     *
     * @param fd the descriptor open on it
     * @param path the file
     * @param mode its permissions
     * @return the answer of the server
     */
    off64_t createExclusive(const int fd, const std::filesystem::path &path,
                            const mode_t mode = CAPIO_ATTRIBUTE_UNCHANGED);

    /**
     * Tell the server that a descriptor was duplicated.
     *
     * @param old_fd the descriptor
     * @param new_fd its copy
     */
    void dup(const int old_fd, const int new_fd);

    /**
     * Tell the server that the thread ends.
     */
    void exitGroup();

    /**
     * Ask how much of a directory can be read, and wait for it.
     *
     * @param fd the descriptor of the directory
     * @param count the bytes wanted
     * @param is64bit whether the call is getdents64
     * @return the answer of the server: up to where the directory can be read
     */
    off64_t getdents(const int fd, const off64_t count, bool is64bit);

    /**
     * Register the thread with the server, and wait for its answer. The process exits if the server
     * refuses it.
     *
     * @param pid the id of the process
     * @param app_name the name of the application
     * @param wait whether the server answers only once the clone of the thread was registered
     */
    void handshake(const long pid, const std::string &app_name, const bool wait = false);

    /**
     * Change the permissions or the owner of a file: of the one open as @p fd, or of @p path if @p
     * fd is -1. Values equal to CAPIO_ATTRIBUTE_UNCHANGED are left as they are.
     *
     * @param fd the descriptor, or -1
     * @param path the file, if @p fd is -1
     * @param mode the permissions
     * @param uid the owner
     * @param gid the group
     * @return 0, -1 if there is no such file, or CAPIO_REPLY_EXCLUDED
     */
    off64_t setattr(const int fd, const std::filesystem::path &path, const mode_t mode,
                    const uid_t uid, const gid_t gid);

    /**
     * Ask for the attributes of an open file.
     *
     * @param fd the descriptor
     * @return the attributes
     */
    struct stat fstat(const int fd);

    /**
     * Memory variant: create a directory.
     *
     * @param path the directory
     * @param mode its permissions
     * @return 0, 1 if the server has the directory already, or the answer of the server
     */
    off64_t mkdir(const std::filesystem::path &path, const mode_t mode = CAPIO_ATTRIBUTE_UNCHANGED);

    /**
     * Memory variant: tell the server that a file was opened.
     *
     * @param fd the descriptor
     * @param path the file
     * @return the answer of the server
     */
    off64_t open(const int fd, const std::filesystem::path &path);

    /**
     * Ask the server to copy between two CAPIO descriptors, at most up to the end of the data that
     * follows @p offset_in. It does not move their file offsets.
     *
     * @param fd_in the source
     * @param fd_out the destination
     * @param offset_in where to copy from
     * @param offset_out where to copy to
     * @param count the bytes to copy
     * @return the number of bytes copied, 0 at the end of the input
     */
    off64_t copyFileRange(const int fd_in, const int fd_out, const off64_t offset_in,
                          const off64_t offset_out, const off64_t count);

    /**
     * FS variant: ask whether a file that is not created by this open can be opened.
     *
     * @param path the file
     * @return whether it can
     */
    bool openFs(const std::filesystem::path &path);

    /**
     * Memory variant: ask how much of a file can be read, and wait for it.
     *
     * @param fd the descriptor
     * @param count the bytes wanted
     * @return up to where the file can be read
     */
    off64_t read(const int fd, const off64_t count);

    /**
     * lseek with SEEK_DATA.
     *
     * @param fd the descriptor
     * @param offset where to look from
     * @return the new offset
     */
    off64_t seekData(const int fd, const off64_t offset);

    /**
     * lseek with SEEK_END.
     *
     * @param fd the descriptor
     * @return the size of the file
     */
    off64_t seekEnd(const int fd);

    /**
     * lseek with SEEK_HOLE.
     *
     * @param fd the descriptor
     * @param offset where to look from
     * @return the new offset
     */
    off64_t seekHole(const int fd, const off64_t offset);

    /**
     * Tell the server the new file offset of a descriptor.
     *
     * @param fd the descriptor
     * @param offset the offset
     * @return the answer of the server
     */
    off64_t seek(const int fd, const off64_t offset);

    /**
     * Ask for the attributes of a file.
     *
     * @param path the file
     * @return the attributes
     */
    struct stat stat(const std::filesystem::path &path);

    /**
     * Remove a file.
     *
     * @param path the file
     * @return the answer of the server: negative if there is no such file, or CAPIO_REPLY_EXCLUDED
     */
    off64_t unlink(const std::filesystem::path &path);

    /**
     * Remove a directory.
     *
     * @param dir_path the directory
     * @return 1 if it was removed, 2 if the server had no such directory, or CAPIO_REPLY_EXCLUDED
     */
    off64_t rmdir(const std::filesystem::path &dir_path);

    /**
     * Tell the server that bytes were written. There is no reply.
     *
     * @param fd the descriptor
     * @param count the bytes written
     */
    void write(const int fd, const off64_t count);

    /**
     * FS variant: wait until the server lets the thread go on with a file.
     *
     * @param path the file
     * @param source_func the function that asks
     * @return the answer of the server
     */
    off64_t consentToProceed(const std::filesystem::path &path, const std::string &source_func);

    /**
     * FS variant: ask how many bytes of a file can be read, waiting for them if needed. Only the
     * descriptor is sent: the server learned its path when the file was opened.
     *
     * @param fd the descriptor
     * @param end_of_read up to where the read wants to get
     * @return up to where the file can be read
     */
    off64_t readFs(const int fd, const off64_t end_of_read);
};

/// @brief The requests of the calling thread, nullptr until it makes them
inline thread_local ClientRequests *client_requests = nullptr;

#endif // CAPIO_POSIX_UTILS_CLIENT_REQUESTS_HPP
