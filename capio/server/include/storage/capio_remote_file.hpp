#ifndef CAPIO_SERVER_CAPIO_REMOTE_FILE_HPP
#define CAPIO_SERVER_CAPIO_REMOTE_FILE_HPP

#include <filesystem>
#include <string>

#include "utils/types.hpp"

class CapioFile;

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

    /// @brief Tell the home that a producer here closed the file
    void forwardClose() const;

    /// @brief Record in CAPIO-CL that the file was committed here, where the home watches for it
    void publishCommit() const;
};

#endif // CAPIO_SERVER_CAPIO_REMOTE_FILE_HPP
