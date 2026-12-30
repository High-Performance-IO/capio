/**
 * @file mpi.hpp
 * @brief MPI-based server-to-server communication backends (`MPIBackend` and `MPISYNCBackend`).
 *
 * Only compiled when `CAPIO_HAS_MPI` is enabled. Membership is fixed to `MPI_COMM_WORLD` and
 * exchanged once via `MPI_Allgather` in `handshake_servers()`. Unlike dynamic backends, MPI
 * cannot detect peer failure or interrupt `read_next_request()` on shutdown (`interrupt()`
 * inherits the default `false`).
 */
#ifndef CAPIO_SERVER_REMOTE_BACKEND_MPI_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_MPI_HPP
#include <mpi.h>
#include <mutex>
#include <unordered_map>

#include "remote/backend.hpp"

/**
 * @brief CAPIO remote backend using `MPI_COMM_WORLD` with lightweight polling receives.
 *
 * Initializes MPI with `MPI_THREAD_MULTIPLE` (aborting if unsupported) and maps processor names
 * to MPI ranks during `handshake_servers()`. `send_mutex` serializes every outgoing message so a
 * request header and its chunked `MPI_Isend` file payload cannot be interleaved by another thread
 * before the receiver calls `recv_file()`. `read_next_request()` posts `MPI_Irecv` and polls with
 * `MPI_Test` + a 200 us `nanosleep()` to avoid spinning a CPU core while idle.
 */
class MPIBackend : public Backend {

  protected:
    MPI_Request req{}; ///< Reusable request handle passed to `MPI_Isend` and freed immediately.
    int rank = -1;     ///< This server's rank within `MPI_COMM_WORLD`.

    /// @brief Serializes outgoing sends across all server threads.
    ///
    /// MPI orders messages from one rank to another only when the sender issues them in order;
    /// without this mutex, another thread's request could arrive between the header and file
    /// payload of `send_file()`, causing `recv_file()` to misread that request as file bytes.
    std::mutex send_mutex;

    std::set<std::string> nodes; ///< All peer hostnames gathered in handshake.
    std::unordered_map<std::string, int> hostname_to_rank; ///< Peer hostname to MPI rank map.
    std::unordered_map<int, std::string> rank_to_hostname; ///< MPI rank to peer hostname map.

    /// @brief Maximum element count per MPI send/receive chunk (1 GiB, below `INT_MAX`).
    static constexpr long MPI_MAX_ELEM_COUNT = 1024L * 1024 * 1024;

  public:
    /**
     * @brief Create the global `MPIBackend` instance and assign it to `backend`.
     * @param argc Argument count forwarded to `MPI_Init_thread()`.
     * @param argv Argument vector forwarded to `MPI_Init_thread()`.
     */
    static void make(int argc, char **argv);

    /**
     * @brief Initialize MPI with `MPI_THREAD_MULTIPLE` and register this rank's processor name.
     * @param argc Argument count forwarded to `MPI_Init_thread()`.
     * @param argv Argument vector forwarded to `MPI_Init_thread()`.
     */
    MPIBackend(int argc, char **argv);

    /// @brief Finalize the MPI runtime via `MPI_Finalize()`.
    ~MPIBackend() override;

    /**
     * @brief Return all server hostnames discovered during `handshake_servers()`.
     * @return Set of hostnames in `MPI_COMM_WORLD`.
     */
    const std::set<std::string> get_nodes() override;

    /**
     * @brief Check whether @p server is a known member of `MPI_COMM_WORLD`.
     *
     * MPI does not detect peer crashes dynamically, so this reflects static communicator
     * membership rather than live socket state.
     *
     * @param server Peer node name to query.
     * @return `true` if @p server is present in `nodes`.
     */
    bool isConnected(const std::string &server) override;

    /**
     * @brief Exchange processor names across all ranks with `MPI_Allgather()` and populate rank
     * lookup maps.
     */
    void handshake_servers() override;

    /**
     * @brief Receive the next server-to-server request using non-blocking `MPI_Irecv()` polled
     * with `MPI_Test()` and short sleeps.
     * @return Decoded `RemoteRequest` tagged with the sender's hostname.
     */
    RemoteRequest read_next_request() override;

    /**
     * @brief Send a request header followed by @p nbytes of file data in chunks of up to
     * `MPI_MAX_ELEM_COUNT` bytes under `send_mutex`.
     *
     * Payload chunks use `MPI_Isend()` + `MPI_Request_free()` so two servers sending files to
     * each other simultaneously do not deadlock waiting for send completion.
     *
     * @param message NUL-terminated serialized request header.
     * @param message_len Length of @p message in bytes (an extra NUL byte is included on send).
     * @param shm Source buffer containing the file payload.
     * @param nbytes Number of payload bytes to send.
     * @param target Destination server hostname.
     */
    void send_file(const char *message, int message_len, char *shm, long int nbytes,
                   const std::string &target) override;

    /**
     * @brief Send a textual request without a file payload via `MPI_Send()` under `send_mutex`.
     * @param message NUL-terminated serialized request buffer.
     * @param message_len Length of @p message in bytes (sent as `message_len + 1`).
     * @param target Destination server hostname.
     */
    void send_request(const char *message, int message_len, const std::string &target) override;

    /**
     * @brief Receive @p bytes_expected payload bytes from @p source in `MPI_MAX_ELEM_COUNT` chunks
     * using blocking `MPI_Recv()`.
     * @param shm Destination buffer of at least @p bytes_expected bytes.
     * @param bytes_expected Exact number of payload bytes expected.
     * @param source Hostname of the peer that sent the preceding request header.
     */
    void recv_file(char *shm, long int bytes_expected, const std::string &source) override;

    /**
     * @brief No-op because MPI uses static `MPI_COMM_WORLD` membership instead of dynamic
     * discovery connections.
     * @param target Unused peer token.
     */
    void connect_to(const std::string &target) override;
};

/**
 * @brief Variant of `MPIBackend` that receives requests with blocking `MPI_Recv()`.
 *
 * Uses synchronous blocking receives in `read_next_request()` instead of the polling loop in
 * `MPIBackend`, trading lower latency for MPI's internal wait behavior.
 */
class MPISYNCBackend final : public MPIBackend {
  public:
    /**
     * @brief Create the global `MPISYNCBackend` instance and assign it to `backend`.
     * @param argc Argument count forwarded to `MPI_Init_thread()`.
     * @param argv Argument vector forwarded to `MPI_Init_thread()`.
     */
    static void make(int argc, char **argv);

    /**
     * @brief Initialize the synchronous MPI backend.
     * @param argc Argument count forwarded to `MPIBackend`.
     * @param argv Argument vector forwarded to `MPIBackend`.
     */
    MPISYNCBackend(int argc, char *argv[]);

    /// @brief Destroy the synchronous MPI backend (`~MPIBackend()` finalizes MPI).
    ~MPISYNCBackend() override;

    /**
     * @brief Receive the next server-to-server request with a blocking `MPI_Recv()`.
     * @return Decoded `RemoteRequest` tagged with the sender's hostname.
     */
    RemoteRequest read_next_request() override;
};

#endif // CAPIO_SERVER_REMOTE_BACKEND_MPI_HPP
