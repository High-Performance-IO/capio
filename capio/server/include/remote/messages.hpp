#ifndef CAPIO_SERVER_REMOTE_MESSAGES_HPP
#define CAPIO_SERVER_REMOTE_MESSAGES_HPP

#include <filesystem>
#include <string>

/// @brief A request to another server: the code, the fields, and the path (or the paths) last, so
/// that it is the rest of the request and may hold spaces
std::string request_message(int code, const std::string &fields, const std::filesystem::path &path);

/// @brief Send a request to the server @p target, as request_message() writes it
void send_request(int code, const std::string &fields, const std::filesystem::path &path,
                  const std::string &target);

#endif // CAPIO_SERVER_REMOTE_MESSAGES_HPP
