#ifndef CAPIO_SERVER_REMOTE_REPLICATION_HPP
#define CAPIO_SERVER_REMOTE_REPLICATION_HPP

#include <filesystem>
#include <string>

#include "utils/types.hpp"

class CapioFile;

/*
 * A producer on a server that is not the home of a file keeps its own copy and sends the home
 * what it writes and closes. The commit goes through CAPIO-CL: the producer's server records it
 * with Engine::setCommitted(), and the home watches for it.
 */

/// @brief Send the home the data [@p offset, @p end) of a file written here. Nothing if this
/// server is the home, or the home is unknown. With @p end equal to @p offset the home only
/// creates the file.
void forward_data(const std::filesystem::path &path, const CapioFile &c_file, off64_t offset,
                  off64_t end);

/// @brief Tell the home that a producer here closed the file, if the home is another server
void forward_close(const std::filesystem::path &path);

/// @brief A producer on another server sent data it wrote, or created the file, here (the home).
/// Called by the remote listener thread.
void receive_data(const std::filesystem::path &path, const std::string &source, off64_t offset,
                  off64_t nbytes);

/// @brief A producer on another server closed the file: count it, and commit the file if its rule
/// is on_close and all closes happened
void receive_close(const std::filesystem::path &path);

/// @brief Commit a file held here when CAPIO-CL says it was committed elsewhere. CAPIO-CL has no
/// notification, so a waiter polls it.
void watch_commit(const std::filesystem::path &path);

#endif // CAPIO_SERVER_REMOTE_REPLICATION_HPP
