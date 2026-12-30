/**
 * @file tailnet_identity.cpp
 * @brief Implementation of `tailnet_hostname_from()` and `TailnetIdentity` directory locking.
 */
#include "remote/backend/tailnet/identity.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <system_error>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include "calf/StdOutLogger.h"

std::string tailnet_hostname_from(const std::string &host_name) {
    std::string label = host_name.substr(0, host_name.find('.'));
    for (auto &c : label) {
        c = std::isalnum(static_cast<unsigned char>(c))
                ? static_cast<char>(std::tolower(static_cast<unsigned char>(c)))
                : '-';
    }
    label.resize(std::min<size_t>(label.size(), 63));
    const auto first = label.find_first_not_of('-');
    if (first == std::string::npos) {
        return "capio";
    }
    label.erase(0, first);
    label.erase(label.find_last_not_of('-') + 1);
    return label;
}

TailnetIdentity::TailnetIdentity(const std::string &base, const std::string &tailnet_hostname)
    // The name may be configured: made a DNS label, it is always a single path component
    : directory((std::filesystem::path(base) / tailnet_hostname_from(tailnet_hostname)).string()) {
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
        throw std::runtime_error("cannot create " + directory + ": " + error.message());
    }
    // It holds the private key of the node
    std::filesystem::permissions(directory, std::filesystem::perms::owner_all, error);

    const std::string lock_path = directory + "/capio.lock";
    lock_fd = open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (lock_fd < 0) {
        throw std::runtime_error("cannot write in " + directory + ": " + std::strerror(errno));
    }
    if (flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
        const int reason = errno;
        if (reason == EWOULDBLOCK) {
            close(lock_fd);
            throw TailnetIdentityInUse("another server named " + tailnet_hostname + " uses " +
                                       directory +
                                       ": every server needs its own "
                                       "capio.backend.config.tailnet.hostname");
        }
        // Some distributed file systems have no locks: the name alone keeps the servers apart
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Cannot lock %s (%s): no other server may be %s",
                         directory.c_str(), std::strerror(reason), tailnet_hostname.c_str());
    }
}

TailnetIdentity::~TailnetIdentity() { close(lock_fd); }
