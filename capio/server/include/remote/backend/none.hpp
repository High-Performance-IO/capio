/**
 * @file none.hpp
 * @brief Single-node no-op communication backend (`NoneBackend`).
 */
#ifndef CAPIO_SERVER_REMOTE_BACKEND_NONE_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_NONE_HPP
#include "remote/backend.hpp"

/**
 * @brief No-op `Backend` used when running a standalone CAPIO server with no peer nodes.
 *
 * All remote communication methods are no-ops, `get_nodes()` contains only the local hostname,
 * and `RemoteListener::run()` returns immediately when the active backend is `NoneBackend`.
 */
class NoneBackend final : public Backend {
  public:
    /**
     * @brief Create the global `NoneBackend` instance and assign it to `backend`.
     * @param argc Argument count passed to the constructor.
     * @param argv Argument vector passed to the constructor.
     */
    static void make(int argc, char **argv);

    /**
     * @brief Construct a single-node backend initialized with the local hostname.
     * @param argc Unused command-line argument count.
     * @param argv Unused command-line argument vector.
     */
    NoneBackend(int argc, char **argv);

    /// @brief Destroy the no-op backend.
    ~NoneBackend() override = default;

    /// @brief No-op handshake for standalone execution.
    void handshake_servers() override;

    /**
     * @brief Return an empty `RemoteRequest` immediately.
     * @return Empty `RemoteRequest` with `get_code() == -1`.
     */
    RemoteRequest read_next_request() override;

    /**
     * @brief No-op file send for standalone execution.
     * @param message Unused request message.
     * @param message_len Unused request length.
     * @param shm Unused payload buffer.
     * @param nbytes Unused payload size.
     * @param target Unused destination server name.
     */
    void send_file(const char *message, int message_len, char *shm, long int nbytes,
                   const std::string &target) override;

    /**
     * @brief No-op request send for standalone execution.
     * @param message Unused request message.
     * @param message_len Unused request length.
     * @param target Unused destination server name.
     */
    void send_request(const char *message, int message_len, const std::string &target) override;

    /**
     * @brief No-op file receive for standalone execution.
     * @param shm Unused destination buffer.
     * @param bytes_expected Unused payload size.
     * @param source Unused source server name.
     */
    void recv_file(char *shm, long int bytes_expected, const std::string &source) override;

    /**
     * @brief No-op peer connection for standalone execution.
     * @param target Unused peer token.
     */
    void connect_to(const std::string &target) override;
};
#endif // CAPIO_SERVER_REMOTE_BACKEND_NONE_HPP
