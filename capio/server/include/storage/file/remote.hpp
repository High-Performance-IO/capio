#ifndef CAPIO_SERVER_STORAGE_FILE_REMOTE_HPP
#define CAPIO_SERVER_STORAGE_FILE_REMOTE_HPP

#include <filesystem>
#include <string>

#include "utils/types.hpp"

class CapioFile;
struct CSCopyFileRange_t;

/**
 * @class CapioRemoteFile
 * @brief What a CapioFile does when its home is another server: it talks to the home through the
 * backend, so that the code that uses the file does not need to know where the file is.
 *
 * It holds no state of its own: a CapioFile builds one for the home it has at that moment, which
 * is why a change of home needs no replacement of the file.
 */
class CapioRemoteFile {
    const std::filesystem::path &_path;
    const std::string _home;

  public:
    CapioRemoteFile(const std::filesystem::path &path, std::string home);

    /// @brief Send the home the data [@p offset, @p end) that @p file holds. With @p end equal to
    /// @p offset the home only creates the file.
    void forwardData(const CapioFile &file, off64_t offset, off64_t end) const;

    /// @brief Ask the home to create the file, which a producer here created
    void create() const;

    /// @brief Tell the home that a producer here closed the file
    void close() const;

    /// @brief Ask the home to unlink the file for client @p tid, whose answer completes the
    /// client's request. With a negative @p tid no client waits: another file was renamed onto
    /// this name, and the home drops it.
    void unlink(int tid) const;

    /// @brief Ask the home to rename the file to @p newpath for client @p tid, or to make it
    /// leave CAPIO_DIR if @p newpath is empty. The home's answer completes the client's request.
    void rename(int tid, const std::filesystem::path &newpath) const;

    /// @brief Ask the home to empty the file for client @p tid, whose answer completes the request.
    void truncate(int tid) const;

    /// @brief Serve client @p tid from @p file, the copy kept here of the file: it answers if
    /// it holds the data, and otherwise asks the home, whose reply answers the client.
    void serve(CapioFile &file, int tid, int fd, off64_t count) const;

    /// @brief As serve(), for the entries of a directory
    void getdents(CapioFile &file, int tid, int fd, off64_t count) const;

    /// @brief Ask the home for the stat of the file for client @p tid, whose reply answers the
    /// client
    void stat(int tid) const;

    /// @brief Ask the home to set the permissions and the owner of the file. No reply.
    void setAttributes(mode_t mode, uid_t uid, gid_t gid) const;

    /// @brief Copy from the file, the input of @p copy: here if the copy kept here holds the
    /// data, and otherwise the home is asked for it
    void copyFileRange(const CSCopyFileRange_t &copy) const;

    /// @brief Record in CAPIO-CL that the file was committed here, where the home watches for it
    void publishCommit() const;
};

#endif // CAPIO_SERVER_STORAGE_FILE_REMOTE_HPP
