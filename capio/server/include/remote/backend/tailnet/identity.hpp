#ifndef CAPIO_SERVER_REMOTE_BACKEND_TAILNET_IDENTITY_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_TAILNET_IDENTITY_HPP

#include <stdexcept>
#include <string>

/**
 * @brief The name that a machine takes in the tailnet when none is configured.
 *
 * It is the first label of @p host_name as a valid DNS label: lower case letters, digits and '-',
 * at most 63 characters. A host name that gives nothing is "capio".
 */
std::string tailnet_hostname_from(const std::string &host_name);

/// @brief Another node of this machine, or of the shared file system, uses the identity
class TailnetIdentityInUse : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

/**
 * @brief The private directory where the node of one server keeps its identity.
 *
 * Servers may share the configured directory, on a shared file system, but two servers with one
 * identity are a single node for Headscale. So each has a subdirectory with its name, and locks it.
 */
class TailnetIdentity {
    std::string directory;
    int lock_fd = -1;

  public:
    /**
     * @brief Create the directory, if it is not there, and lock it.
     * @param base Directory that the servers may share, as it is configured
     * @param tailnet_hostname Name of the server in the tailnet, which is unique there
     * @throws TailnetIdentityInUse If another server uses the directory.
     * @throws std::runtime_error If the directory cannot be created.
     */
    TailnetIdentity(const std::string &base, const std::string &tailnet_hostname);

    /// Leave the directory to the next server with this name
    ~TailnetIdentity();

    TailnetIdentity(const TailnetIdentity &)            = delete;
    TailnetIdentity &operator=(const TailnetIdentity &) = delete;

    /// @return The directory of this server, a subdirectory of the configured one
    [[nodiscard]] const std::string &path() const { return directory; }
};

#endif // CAPIO_SERVER_REMOTE_BACKEND_TAILNET_IDENTITY_HPP
