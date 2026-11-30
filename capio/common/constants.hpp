#ifndef CAPIO_COMMON_CONSTANTS_HPP
#define CAPIO_COMMON_CONSTANTS_HPP

#include <array>
#include <climits>
#include <string_view>

#include <sys/types.h>

#include "common/dirent.hpp"

// CAPIO files constants
constexpr size_t CAPIO_DEFAULT_DIR_INITIAL_SIZE   = 1024L * 1024 * 1024;
constexpr off64_t CAPIO_DEFAULT_FILE_INITIAL_SIZE = 1024L * 1024 * 1024 * 4;

// CAPIO backend constants
constexpr char CAPIO_MCAST_ADV_DEFAULT_ADDR[]       = "224.0.0.2";
constexpr unsigned int CAPIO_MCAST_ADV_DEFAULT_PORT = 22334;
constexpr char CAPIO_MTCL_DEFAULT_PROTOCOL[]        = "TCP";
constexpr int CAPIO_MTCL_DEFAULT_PORT               = 7600;
constexpr int CAPIO_MTCL_DEFAULT_POLL_INTERVAL      = 1000000;

// CAPIO file location service constants, in milliseconds
constexpr long CAPIO_LOCATION_QUERY_TIMEOUT_DEFAULT_MS    = 5000;
constexpr long CAPIO_LOCATION_REQUERY_INTERVAL_DEFAULT_MS = 500;

// CAPIO available discovery service
constexpr char CAPIO_MCAST_PROTO_FLAG[]           = "mcast";
constexpr char CAPIO_FS_PROTO_FLAG[]              = "fs";
constexpr char CAPIO_FS_DEFAULT_TOKEN_DIRECTORY[] = ".capio_tokens/";

/// @brief FS variant: the record that the server sends in place of the entries of a directory, to
/// let the kernel list it. Every byte is 0xFF, which no entry is.
/// TODO: marker.fill(0xFF) once CAPIO moves to C++20, where std::array::fill is constexpr
inline constexpr auto KERNEL_LISTS_MARKER = [] {
    std::array<unsigned char, sizeof(linux_dirent64)> marker{};
    for (auto &byte : marker) {
        byte = 0xFF;
    }
    return marker;
}();

/// @brief FS variant: the number of bytes to wait for to wait for the commit of a file
constexpr off64_t CAPIO_UNTIL_COMMIT_FS = LLONG_MAX;

/// @brief What a client prints when the server refuses it, because its workflow uses the other
/// library (see handshake_named_request)
constexpr char CAPIO_REFUSED_MEMORY_CLIENT_MESSAGE[] =
    "CAPIO: this process uses libcapio_posix.so (memory), but its workflow uses "
    "libcapio_posix_fs.so: the two cannot be mixed in a workflow. Fix LD_PRELOAD.\n";
constexpr char CAPIO_REFUSED_FS_CLIENT_MESSAGE[] =
    "CAPIO: this process uses libcapio_posix_fs.so (file system), but its workflow uses "
    "libcapio_posix.so: the two cannot be mixed in a workflow. Fix LD_PRELOAD.\n";
/// @brief What an FS client prints when its CAPIO_DIR is not the directory its server streams
/// through (-r, or the CAPIO_DIR of the first FS client)
constexpr char CAPIO_REFUSED_ROOT_CLIENT_MESSAGE[] =
    "CAPIO: the CAPIO_DIR of this process is not the directory its server streams through (the "
    "server's -r, or the CAPIO_DIR of its first file system client). Fix CAPIO_DIR.\n";

// CAPIO default values for shared memory
constexpr char CAPIO_DEFAULT_WORKFLOW_NAME[] = "CAPIO";
constexpr char CAPIO_DEFAULT_APP_NAME[]      = "default_app";
constexpr char CAPIO_SHM_CANARY_ERROR[] =
    "FATAL ERROR:  Shared memories for workflow %s already "
    "exists. One of two (or both) reasons are to blame: \n             "
    "either a previous run of CAPIO terminated without "
    "cleaning up memory, or another instance of CAPIO\n             "
    "is already running. Clean shared memory and then retry";

// CAPIO communication constants
constexpr int CAPIO_REQ_BUFF_CNT               = 512; // Max number of elements inside buffers
constexpr int CAPIO_CACHE_LINES_DEFAULT        = 10;
constexpr int CAPIO_CACHE_LINE_SIZE_DEFAULT    = 256 * 1024;
constexpr size_t CAPIO_SERVER_REQUEST_MAX_SIZE = sizeof(char) * (PATH_MAX + 81920);
constexpr size_t CAPIO_REQ_MAX_SIZE            = 256 * sizeof(char);

constexpr int CAPIO_SEM_RETRIES         = 100;
constexpr int THEORETICAL_SIZE_DIRENT64 = sizeof(ino64_t) + sizeof(off64_t) +
                                          sizeof(unsigned short) + sizeof(unsigned char) +
                                          sizeof(char) * NAME_MAX;

// CAPIO POSIX return codes
constexpr int CAPIO_POSIX_SYSCALL_ERRNO        = -1;
constexpr int CAPIO_POSIX_SYSCALL_REQUEST_SKIP = -2;
constexpr int CAPIO_POSIX_SYSCALL_SKIP         = 1;
constexpr int CAPIO_POSIX_SYSCALL_SUCCESS      = 0;

// Sector end returned when no sector holds data at the requested offset
constexpr off64_t CAPIO_SECTOR_NOT_FOUND = -1;

// CAPIO common - shared memory constant names
constexpr char SHM_FIRST_ELEM[]        = "_first_elem_";
constexpr char SHM_LAST_ELEM[]         = "_last_elem_";
constexpr char SHM_MUTEX_PREFIX[]      = "_mutex_";
constexpr char SHM_SEM_ELEMS[]         = "_sem_num_elems_";
constexpr char SHM_SEM_EMPTY[]         = "_sem_num_empty_";
constexpr char SHM_SPSC_PREFIX_WRITE[] = "capio_write_tid_";
constexpr char SHM_SPSC_PREFIX_READ[]  = "capio_read_tid_";

// The snapshot of the descriptors of a thread that execs, followed by its tid
constexpr char SHM_SNAPSHOT_PREFIX[] = "/dev/shm/capio_snapshot_";

// CAPIO common - shared channel by client and server
constexpr char SHM_COMM_CHAN_NAME[]      = "request_buffer";
constexpr char SHM_COMM_CHAN_NAME_RESP[] = "response_buffer_";

// CAPIO logger - shm errors
constexpr char CAPIO_SHM_OPEN_ERROR[] =
    "Unable to open shared memory segment. Could it be that another instance of capio server is "
    "running with the same WORKFLOW_NAME?";

// Note: Ensure CAPIO_VERSION is defined as a string literal, e.g., #define CAPIO_VERSION "1.0.0"
constexpr char CAPIO_LOG_SERVER_BANNER[14][80] = {
    "",
    "\033[1;34m  /$$$$$$   /$$$$$$  /$$$$$$$  \033[0;96m /$$$$$$  /$$$$$$ ",
    "\033[1;34m /$$__  $$ /$$__  $$| $$__  $$ \033[0;96m|_ $$_/ /$$__  $$",
    "\033[1;34m| $$  \\__/| $$  \\ $$| $$  \\ $$ \033[0;96m | $$  | $$  \\ $$",
    "\033[1;34m| $$      | $$$$$$$$| $$$$$$$/  \033[0;96m| $$  | $$  | $$",
    "\033[1;34m| $$      | $$__  $$| $$____/   \033[0;96m| $$  | $$  | $$",
    "\033[1;34m| $$    $$| $$  | $$| $$        \033[0;96m| $$  | $$  | $$",
    "\033[1;34m|  $$$$$$/| $$  | $$| $$        \033[0;96m/$$$$$$|  $$$$$$/",
    "\033[1;34m \\______/ |__/  |__/|__/       \033[0;96m|______/ \\______/",
    "",
    "\033[0m   CAPIO - Cross Application Programmable IO         ",
    "",
    "                     V. " CAPIO_VERSION,
    "",
};

// Server - Warning banners
constexpr char CAPIO_LOG_SERVER_CLI_LOGGING_ENABLED_WARNING[6][80] = {
    "\033[1;33m|==================================================================|\033[0m",
    "\033[1;33m| you are running a build of CAPIO with logging enabled.           |\033[0m",
    "\033[1;33m| this will have impact on performance. you should recompile CAPIO |\033[0m",
    "\033[1;33m| with -DCAPIO_LOG=FALSE                                           |\033[0m",
    "\033[1;33m|==================================================================|\033[0m",
    ""};

constexpr char CAPIO_LOG_SERVER_CLI_CONT_ON_ERR_WARNING[8][80] = {
    "\033[1;31m|==================================================================|\033[0m",
    "\033[1;31m|           you are running CAPIO with --continue-on-error         |\033[0m",
    "\033[1;31m|       This is extremely dangerous as CAPIO server will continue  |\033[0m",
    "\033[1;31m|              its execution even if it should terminate.          |\033[0m",
    "\033[1;31m|                                                                  |\033[0m",
    "\033[1;31m|                     USE IT AT YOUR OWN RISK                      |\033[0m",
    "\033[1;31m|==================================================================|\033[0m",
    ""};

// CAPIO server configuration: the description of each option, shown in the template printed by
// `capio_server --genconf` (see RuntimeConfiguration)
constexpr char CAPIO_SERVER_CONFIG_ROOT_HELP[] =
    "Real directory of the virtual '/' that the applications see (their CAPIO_DIR), where "
    "file system streaming keeps the files and their commit tokens. It must exist. If empty, "
    "it is the CAPIO_DIR of the first file system streaming client, and until then every file "
    "stays in memory.";
constexpr char CAPIO_SERVER_CONFIG_METADATA_DIR_HELP[] =
    "Directory, shared among the servers of a workflow, where CAPIO-CL keeps the counters of "
    "on_close:N. If empty, it is capio.root.";
constexpr char CAPIO_SERVER_CONFIG_CONTINUE_ON_ERROR_HELP[] =
    "Debug only: keep running after a fatal error. Requires a build with -DCAPIO_LOG=TRUE. "
    "Behaviour after a fatal error is undefined.";
constexpr char CAPIO_SERVER_CONFIG_FILE_INITIAL_SIZE_HELP[] =
    "Bytes preallocated for each new file. Larger values reduce reallocations but use more "
    "memory.";
constexpr char CAPIO_SERVER_CONFIG_PREFETCH_DATA_SIZE_HELP[] =
    "Minimum size in bytes of each data transfer between nodes (0 = no prefetching).";
constexpr char CAPIO_SERVER_CONFIG_CACHE_LINES_HELP[] =
    "Number of cache lines shared with each application. Applications must be started with "
    "the same value in CAPIO_CACHE_LINES.";
constexpr char CAPIO_SERVER_CONFIG_CACHE_LINE_SIZE_HELP[] =
    "Size in bytes of a cache line. Applications must be started with the same value in "
    "CAPIO_CACHE_LINE_SIZE.";
constexpr char CAPIO_SERVER_CONFIG_DISCOVERY_TYPE_HELP[] =
    "How CAPIO servers find each other: either 'mcast' (UDP multicast) or 'fs' (token files in a "
    "shared directory). Settings of each one are listed in config.";
constexpr char CAPIO_SERVER_CONFIG_MCAST_ADDRESS_HELP[] =
    "Multicast group used by the 'mcast' discovery.";
constexpr char CAPIO_SERVER_CONFIG_MCAST_PORT_HELP[] =
    "UDP port used by the 'mcast' discovery.";
constexpr char CAPIO_SERVER_CONFIG_TOKEN_DIRECTORY_HELP[] =
    "Directory, shared among all nodes, used by the 'fs' discovery.";
constexpr char CAPIO_SERVER_CONFIG_BACKEND_TYPE_HELP[] =
    "Backend used to communicate with other CAPIO servers: "
#ifdef CAPIO_HAS_MPI
    "'none' (single node), 'mtcl', 'mpi' or 'mpisync'. "
#else
    "'none' (single node) or 'mtcl'. "
#endif
    "Unknown backends fall back to 'none' with a warning. The settings of 'mtcl' are listed in "
    "config"
#ifdef CAPIO_HAS_MPI
    "; 'none', 'mpi' and 'mpisync' have no settings."
#else
    "; 'none' has no settings."
#endif
    ;
constexpr char CAPIO_SERVER_CONFIG_MTCL_PROTOCOL_HELP[] =
    "MTCL protocol, see https://github.com/ParaGroup/MTCL for the supported ones.";
constexpr char CAPIO_SERVER_CONFIG_MTCL_PORT_HELP[] =
    "Port on which MTCL listens for other CAPIO servers.";
constexpr char CAPIO_SERVER_CONFIG_MTCL_POLL_INTERVAL_HELP[] =
    "Microseconds between MTCL polls. Also sets the discovery advertisement period.";
constexpr char CAPIO_SERVER_CONFIG_LOCATION_QUERY_TIMEOUT_HELP[] =
    "Milliseconds a lookup of a file's home waits for the other servers to answer.";
constexpr char CAPIO_SERVER_CONFIG_LOCATION_REQUERY_INTERVAL_HELP[] =
    "Milliseconds between the lookups of a server waiting for a file to be created.";
constexpr char CAPIO_SERVER_CONFIG_CL_CONFIG_PATH_HELP[] =
    "CAPIO-CL JSON file describing the workflow. If empty, CAPIO runs without a workflow "
    "description. Names inside it are paths of the virtual file system: 'd/f' and '/d/f' both "
    "mean CAPIO_DIR/d/f.";
constexpr char CAPIO_SERVER_CONFIG_CL_RESOLVE_PATH_HELP[] =
    "Prefix used to resolve relative paths found in the CAPIO-CL JSON file.";
constexpr char CAPIO_SERVER_CONFIG_CL_WORKFLOW_NAME_HELP[] =
    "Workflow name. If set, it overrides the name in the CAPIO-CL JSON file. If unset, it is the "
    "name in the JSON file, or CAPIO without one. Applications must be started with the same "
    "value in CAPIO_WORKFLOW_NAME.";
constexpr char CAPIO_SERVER_CONFIG_CL_STORE_ALL_IN_MEMORY_HELP[] =
    "Keep every file in memory, ignoring the storage policy of the CAPIO-CL JSON file.";
constexpr char CAPIO_SERVER_CONFIG_CL_DYNAMIC_API_ENABLED_HELP[] =
    "Start the CAPIO-CL API server to change the workflow configuration at runtime, instead "
    "of reading a JSON file.";
constexpr char CAPIO_SERVER_CONFIG_CL_DYNAMIC_API_IP_HELP[] =
    "Multicast group of the API.";
constexpr char CAPIO_SERVER_CONFIG_CL_DYNAMIC_API_PORT_HELP[] =
    "Port of the API.";
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_ENABLED_HELP[] =
    "Commits and home nodes are exchanged among the CAPIO-CL engines over UDP multicast.";
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_DELAY_HELP[] =
    "Milliseconds between multicast monitor operations.";
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_COMMIT_IP_HELP[] =
    "Multicast group used to exchange commit messages.";
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_COMMIT_PORT_HELP[] =
    "Port used to exchange commit messages.";
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_HOMENODE_IP_HELP[] =
    "Multicast group used to exchange home node messages.";
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_HOMENODE_PORT_HELP[] =
    "Port used to exchange home node messages.";
constexpr char CAPIO_SERVER_CONFIG_CL_FS_ENABLED_HELP[] =
    "Commits and home nodes are recorded as token files next to the files, which a server "
    "that starts later still finds. Enabled by the server when capio.root is set.";
constexpr char CAPIO_SERVER_CONFIG_CL_FS_ROOT_HELP[] =
    "Real directory of the virtual '/' for the token files. Set from capio.root.";
constexpr char CAPIO_SERVER_CONFIG_CL_FS_METADATA_DIR_HELP[] =
    "Directory, shared among nodes, where the filesystem monitor keeps the on_close counters. "
    "Set from capio.metadata_dir, or capio.root.";
constexpr char CAPIO_SERVER_CONFIG_CAPIOCL_HELP[] =
    "Options forwarded to CAPIO-CL, with the values the CAPIO server gives it. The commented keys are "
    "chosen by the server: uncomment one, together with the names above it, only to override it.";

#endif // CAPIO_COMMON_CONSTANTS_HPP
