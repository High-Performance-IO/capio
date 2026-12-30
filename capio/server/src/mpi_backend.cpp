/**
 * @file mpi_backend.cpp
 * @brief `MPIBackend` and `MPISYNCBackend` implementations over `MPI_COMM_WORLD`.
 */
#include "remote/backend/mpi.hpp"

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "common/constants.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/server_state.hpp"

#include <algorithm>
#include <vector>

void MPIBackend::make(int argc, char **argv) { backend = new MPIBackend(argc, argv); }

MPIBackend::MPIBackend(int argc, char **argv) : Backend(MPI_MAX_PROCESSOR_NAME) {
    int node_name_len, provided;
    START_LOG(gettid(), "call()");
    LOG("Created a MPI backend");
    MPI_Init_thread(&argc, &argv, MPI_THREAD_MULTIPLE, &provided);
    MPI_Comm_size(MPI_COMM_WORLD, &n_servers);
    LOG("Does MPI has multithreading support? %s (%d)",
        provided == MPI_THREAD_MULTIPLE ? "yes" : "no", provided);
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    LOG("node_rank=%d", rank);
    if (provided != MPI_THREAD_MULTIPLE) {
        LOG("Error: The threading support level is not MPI_THREAD_MULTIPLE (is %d)", provided);
        MPI_Abort(MPI_COMM_WORLD, EXIT_FAILURE);
    }

    MPI_Get_processor_name(node_name.data(), &node_name_len);
    LOG("Node name = %s, length=%d", node_name.data(), node_name_len);
    nodes.emplace(node_name);
    rank_to_hostname[rank]      = node_name;
    hostname_to_rank[node_name] = rank;
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_STATUS, "initialization completed.");
}

MPIBackend::~MPIBackend() {
    START_LOG(gettid(), "Call()");
    MPI_Finalize();
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "teardown completed.");
}

const std::set<std::string> MPIBackend::get_nodes() { return nodes; }

bool MPIBackend::isConnected(const std::string &server) { return nodes.count(server) != 0; }

void MPIBackend::handshake_servers() {
    START_LOG(gettid(), "call()");

    std::vector local_name(MPI_MAX_PROCESSOR_NAME, '\0');
    std::copy(node_name.begin(), node_name.end(), local_name.begin());
    std::vector names(n_servers * MPI_MAX_PROCESSOR_NAME, '\0');

    MPI_Allgather(local_name.data(), MPI_MAX_PROCESSOR_NAME, MPI_CHAR, names.data(),
                  MPI_MAX_PROCESSOR_NAME, MPI_CHAR, MPI_COMM_WORLD);

    for (int i = 0; i < n_servers; i += 1) {
        const auto begin = names.begin() + i * MPI_MAX_PROCESSOR_NAME;
        const std::string hostname(begin, std::find(begin, begin + MPI_MAX_PROCESSOR_NAME, '\0'));
        nodes.emplace(hostname);
        hostname_to_rank[hostname] = i;
        rank_to_hostname[i]        = hostname;
    }
}

RemoteRequest MPIBackend::read_next_request() {
    START_LOG(gettid(), "call()");
    MPI_Status status;
    char *buff = new char[CAPIO_SERVER_REQUEST_MAX_SIZE];
    LOG("initiating a lightweight MPI receive");
    MPI_Request request;
    int received = 0;

    // receive from server
    MPI_Irecv(buff, CAPIO_SERVER_REQUEST_MAX_SIZE, MPI_CHAR, MPI_ANY_SOURCE, 0, MPI_COMM_WORLD,
              &request);
    struct timespec sleepTime, returnTime;
    sleepTime.tv_sec  = 0;
    sleepTime.tv_nsec = 200000;

    while (!received) {
        MPI_Test(&request, &received, &status);
        nanosleep(&sleepTime, &returnTime);
    }
    int bytes_received;
    MPI_Get_count(&status, MPI_CHAR, &bytes_received);

    LOG("receive completed!");
    return {buff, rank_to_hostname[status.MPI_SOURCE]};
}
void MPIBackend::send_request(const char *message, int message_len, const std::string &target) {
    START_LOG(gettid(), "call(message=%s, message_len=%d, target=%s)", message, message_len,
              target.c_str());
    const std::lock_guard lg(send_mutex);
    const auto mpi_target = hostname_to_rank[target];
    LOG("MPI_rank for target %s is %d", target.c_str(), mpi_target);

    MPI_Send(message, message_len + 1, MPI_CHAR, mpi_target, 0, MPI_COMM_WORLD);
}

void MPIBackend::send_file(const char *message, const int message_len, char *shm,
                           const long int nbytes, const std::string &target) {
    START_LOG(gettid(), "call(%s, %d, %.50s, %ld, %s)", message, message_len, shm, nbytes,
              target.c_str());
    int elem_to_snd = 0;
    const std::lock_guard lg(send_mutex);
    int dest = hostname_to_rank[target];

    MPI_Send(message, message_len + 1, MPI_CHAR, dest, 0, MPI_COMM_WORLD);
    for (long int k = 0; k < nbytes; k += elem_to_snd) {
        // Compute the maximum amount to send for this chunk
        elem_to_snd = static_cast<int>(std::min(nbytes - k, MPI_MAX_ELEM_COUNT));

        LOG("Sending %d bytes to %d with offset from beginning odf k=%ld", elem_to_snd, dest, k);
        MPI_Isend(shm + k, elem_to_snd, MPI_BYTE, dest, 0, MPI_COMM_WORLD, &req);
        // Completes on its own: the server never waits for it, as that could deadlock two servers
        // sending each other files
        MPI_Request_free(&req);
        LOG("Sent chunk of %d bytes", elem_to_snd);
    }
}

void MPIBackend::recv_file(char *shm, long int bytes_expected, const std::string &source) {
    START_LOG(gettid(), "call(shm=%ld, source=%s, bytes_expected=%ld)", shm, source.c_str(),
              bytes_expected);
    MPI_Status status;
    int bytes_received = 0, count = 0, source_rank = hostname_to_rank[source];
    LOG("Is buffer valid? %s",
        shm != nullptr ? "yes" : "NO! a nullptr was given to recv_file. this will make MPI crash!");
    for (long int k = 0; k < bytes_expected; k += bytes_received) {

        count = static_cast<int>(std::min(bytes_expected - k, MPI_MAX_ELEM_COUNT));

        LOG("Expected %ld bytes from %s with offset from beginning odf k=%ld", count,
            source.c_str(), k);
        MPI_Recv(shm + k, count, MPI_BYTE, source_rank, 0, MPI_COMM_WORLD, &status);
        LOG("Received chunk");
        MPI_Get_count(&status, MPI_BYTE, &bytes_received);
        LOG("Chunk size is %ld bytes", bytes_received);
    }
}
void MPIBackend::connect_to(const std::string &target) { return; }

void MPISYNCBackend::make(int argc, char **argv) { backend = new MPISYNCBackend(argc, argv); }

MPISYNCBackend::MPISYNCBackend(int argc, char *argv[]) : MPIBackend(argc, argv) {
    START_LOG(gettid(), "call()");
    LOG("Wrapped MPI backend with MPISYC backend");
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_STATUS, "initialization completed.");
}

MPISYNCBackend::~MPISYNCBackend() = default; // ~MPIBackend finalizes MPI

RemoteRequest MPISYNCBackend::read_next_request() {
    START_LOG(gettid(), "call()");
    MPI_Status status;
    char *buff = new char[CAPIO_SERVER_REQUEST_MAX_SIZE];
    LOG("initiating a synchronized MPI receive");
    MPI_Recv(buff, CAPIO_SERVER_REQUEST_MAX_SIZE, MPI_CHAR, MPI_ANY_SOURCE, 0, MPI_COMM_WORLD,
             &status); // receive from server

    LOG("receive completed!");
    return {buff, rank_to_hostname[status.MPI_SOURCE]};
}
