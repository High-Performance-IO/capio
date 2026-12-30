/**
 * @file constants.hpp
 * @brief Shared compile-time constants, protocol limits, IPC naming prefixes, and server
 * configuration help text used across CAPIO's POSIX client libraries and server.
 */
#ifndef CAPIO_COMMON_CONSTANTS_HPP
#define CAPIO_COMMON_CONSTANTS_HPP

#include <array>
#include <climits>
#include <string_view>

#include <fcntl.h>
#include <sys/types.h>

#if __has_include(<linux/close_range.h>)
#include <linux/close_range.h>
#endif

// io_uring is in the kernel headers since Linux 5.1. CAPIO serves it with those of Linux 5.18,
// which have IORING_OP_MSG_RING: IORING_ENTER_REGISTERED_RING, a macro, comes with it
#if __has_include(<linux/io_uring.h>)
#include <linux/io_uring.h>
#ifdef IORING_ENTER_REGISTERED_RING
#define CAPIO_HAS_IO_URING 1
#endif
#endif

#include "common/dirent.hpp"

/// @brief Fallback definition of `CLOSE_RANGE_CLOEXEC` for older kernel headers (e.g. RHEL 8).
#ifndef CLOSE_RANGE_CLOEXEC
#define CLOSE_RANGE_CLOEXEC (1U << 2)
#endif
/// @brief Fallback definition of `RWH_WRITE_LIFE_NOT_SET` for glibc versions before 2.34.
#ifndef RWH_WRITE_LIFE_NOT_SET
#define RWH_WRITE_LIFE_NOT_SET 0
#endif

/// @brief Default initial buffer capacity allocated for an in-memory CAPIO directory, in bytes.
constexpr size_t CAPIO_DEFAULT_DIR_INITIAL_SIZE   = 1024L * 1024 * 1024;
/// @brief Default initial buffer capacity allocated for an in-memory CAPIO regular file, in bytes.
constexpr off64_t CAPIO_DEFAULT_FILE_INITIAL_SIZE = 1024L * 1024 * 1024 * 4;

/// @brief Default UDP multicast group address used by the `mcast` server discovery service.
constexpr char CAPIO_MCAST_ADV_DEFAULT_ADDR[]       = "224.0.0.2";
/// @brief Default UDP port used by the `mcast` server discovery service.
constexpr unsigned int CAPIO_MCAST_ADV_DEFAULT_PORT = 22334;
/// @brief Default transport protocol passed to the MTCL communication backend.
constexpr char CAPIO_MTCL_DEFAULT_PROTOCOL[]        = "TCP";
/// @brief Default listening TCP port for the MTCL communication backend.
constexpr int CAPIO_MTCL_DEFAULT_PORT               = 7600;
/// @brief Default polling and advertisement interval for the MTCL backend, in microseconds.
constexpr int CAPIO_MTCL_DEFAULT_POLL_INTERVAL      = 1000000;

/// @brief Default timeout when waiting for peer servers to answer a file location query, in ms.
constexpr long CAPIO_LOCATION_QUERY_TIMEOUT_DEFAULT_MS    = 5000;
/// @brief Default interval between repeated peer location queries while waiting for a file, in ms.
constexpr long CAPIO_LOCATION_REQUERY_INTERVAL_DEFAULT_MS = 500;
/// @brief Default upper bound for exponential backoff polling while waiting for files/commits, in
/// ms.
constexpr long CAPIO_POLL_MAX_INTERVAL_DEFAULT_MS         = 100;

/// @brief Configuration identifier selecting UDP multicast peer discovery (`mcast`).
constexpr char CAPIO_MCAST_PROTO_FLAG[]               = "mcast";
/// @brief Configuration identifier selecting shared file-system token peer discovery (`fs`).
constexpr char CAPIO_FS_PROTO_FLAG[]                  = "fs";
/// @brief Configuration identifier selecting Headscale/tailnet peer discovery (`headscale`).
constexpr char CAPIO_HEADSCALE_PROTO_FLAG[]           = "headscale";
/// @brief Default port on which servers accept peer connections inside the tailnet.
constexpr int CAPIO_TAILNET_DEFAULT_PORT              = 7601;
/// @brief Default port on which the control service listens inside the tailnet.
constexpr int CAPIO_CONTROL_TAILNET_DEFAULT_PORT      = 7602;
/// @brief Default timeout when relaying a control request to another server, in milliseconds.
constexpr long CAPIO_CONTROL_RELAY_TIMEOUT_DEFAULT_MS = 5000;
/// @brief Default shared directory used by the `fs` discovery service to store peer token files.
constexpr char CAPIO_FS_DEFAULT_TOKEN_DIRECTORY[]     = ".capio_tokens/";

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

/// @brief Diagnostic printed by a memory-variant client when the workflow runs in FS mode.
constexpr char CAPIO_REFUSED_MEMORY_CLIENT_MESSAGE[] =
    "CAPIO: this process uses libcapio_posix.so (memory), but its workflow uses "
    "libcapio_posix_fs.so: the two cannot be mixed in a workflow. Fix LD_PRELOAD.\n";
/// @brief Diagnostic printed by an FS-variant client when the workflow runs in memory mode.
constexpr char CAPIO_REFUSED_FS_CLIENT_MESSAGE[] =
    "CAPIO: this process uses libcapio_posix_fs.so (file system), but its workflow uses "
    "libcapio_posix.so: the two cannot be mixed in a workflow. Fix LD_PRELOAD.\n";
/// @brief Diagnostic printed by an FS-variant client whose `CAPIO_DIR` does not match the server's
/// streaming root (`capio.root` / `-r`, or the `CAPIO_DIR` of the first FS client).
constexpr char CAPIO_REFUSED_ROOT_CLIENT_MESSAGE[] =
    "CAPIO: the CAPIO_DIR of this process is not the directory its server streams through (the "
    "server's -r, or the CAPIO_DIR of its first file system client). Fix CAPIO_DIR.\n";

/// @brief Default workflow name used when `CAPIO_WORKFLOW_NAME` and CAPIO-CL do not specify one.
constexpr char CAPIO_DEFAULT_WORKFLOW_NAME[] = "CAPIO";
/// @brief Default application name used when `CAPIO_APP_NAME` is not set.
constexpr char CAPIO_DEFAULT_APP_NAME[]      = "default_app";
/// @brief Fatal message shown by ShmCanary when shared memory for the same workflow already exists.
constexpr char CAPIO_SHM_CANARY_ERROR[] =
    "FATAL ERROR:  Shared memories for workflow %s already "
    "exists. One of two (or both) reasons are to blame: \n             "
    "either a previous run of CAPIO terminated without "
    "cleaning up memory, or another instance of CAPIO\n             "
    "is already running. Clean shared memory and then retry";

/// @brief Capacity (number of fixed-size slots) of the shared client-to-server request queue.
constexpr int CAPIO_REQ_BUFF_CNT               = 512;
/// @brief Default number of cache lines in each client thread's shared-memory data queue.
constexpr int CAPIO_CACHE_LINES_DEFAULT        = 10;
/// @brief Default size of each client data cache line, in bytes.
constexpr int CAPIO_CACHE_LINE_SIZE_DEFAULT    = 256 * 1024;
/// @brief Maximum size of a serialized server-to-server control or metadata request, in bytes.
constexpr size_t CAPIO_SERVER_REQUEST_MAX_SIZE = sizeof(char) * (PATH_MAX + 81920);
/// @brief Fixed size of every client-to-server request message slot, in bytes.
constexpr size_t CAPIO_REQ_MAX_SIZE            = 256 * sizeof(char);

/// @brief Retry limit for semaphore wait/acquisition loops.
constexpr int CAPIO_SEM_RETRIES         = 100;
/// @brief Worst-case byte size of a single serialized `linux_dirent64` entry with a `NAME_MAX`
/// name.
constexpr int THEORETICAL_SIZE_DIRENT64 = sizeof(ino64_t) + sizeof(off64_t) +
                                          sizeof(unsigned short) + sizeof(unsigned char) +
                                          sizeof(char) * NAME_MAX;

/// @brief Sentinel offset returned by SectorMap when no written sector covers the requested offset.
constexpr off64_t CAPIO_SECTOR_NOT_FOUND = -1;

/// @brief Shared-memory name infix for a Queue's head (read) index.
constexpr char SHM_FIRST_ELEM[]        = "_first_elem_";
/// @brief Shared-memory name infix for a Queue's tail (write) index.
constexpr char SHM_LAST_ELEM[]         = "_last_elem_";
/// @brief Named-semaphore infix protecting concurrent access to a shared CircularBuffer.
constexpr char SHM_MUTEX_PREFIX[]      = "_mutex_";
/// @brief Named-semaphore infix counting occupied elements in a Queue.
constexpr char SHM_SEM_ELEMS[]         = "_sem_num_elems_";
/// @brief Named-semaphore infix counting free slots in a Queue.
constexpr char SHM_SEM_EMPTY[]         = "_sem_num_empty_";
/// @brief Shared-memory prefix for a thread's client-to-server SPSC data transfer queue.
constexpr char SHM_SPSC_PREFIX_WRITE[] = "capio_write_tid_";
/// @brief Shared-memory prefix for a thread's server-to-client SPSC data transfer queue.
constexpr char SHM_SPSC_PREFIX_READ[]  = "capio_read_tid_";

/// @brief Path prefix under `/dev/shm` for serialized file-descriptor snapshots passed across
/// `exec`.
constexpr char SHM_SNAPSHOT_PREFIX[] = "/dev/shm/capio_snapshot_";

/// @brief Base name of the shared circular buffer carrying client requests to the server.
constexpr char SHM_COMM_CHAN_NAME[]      = "request_buffer";
/// @brief Base-name prefix of each client thread's shared response queue (`response_buffer_<tid>`).
constexpr char SHM_COMM_CHAN_NAME_RESP[] = "response_buffer_";

/// @brief Error message logged when opening a shared-memory segment fails.
constexpr char CAPIO_SHM_OPEN_ERROR[] =
    "Unable to open shared memory segment. Could it be that another instance of capio server is "
    "running with the same WORKFLOW_NAME?";

/// @brief Startup ASCII banner printed by `capio_server`.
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

/// @brief Startup warning banner printed when `capio_server` was built with `-DCAPIO_LOG=ON`.
constexpr char CAPIO_LOG_SERVER_CLI_LOGGING_ENABLED_WARNING[6][80] = {
    "\033[1;33m|==================================================================|\033[0m",
    "\033[1;33m| you are running a build of CAPIO with logging enabled.           |\033[0m",
    "\033[1;33m| this will have impact on performance. you should recompile CAPIO |\033[0m",
    "\033[1;33m| with -DCAPIO_LOG=FALSE                                           |\033[0m",
    "\033[1;33m|==================================================================|\033[0m",
    ""};

/// @brief Startup warning banner printed when `capio_server` is run with `--continue-on-error`.
constexpr char CAPIO_LOG_SERVER_CLI_CONT_ON_ERR_WARNING[8][80] = {
    "\033[1;31m|==================================================================|\033[0m",
    "\033[1;31m|           you are running CAPIO with --continue-on-error         |\033[0m",
    "\033[1;31m|       This is extremely dangerous as CAPIO server will continue  |\033[0m",
    "\033[1;31m|              its execution even if it should terminate.          |\033[0m",
    "\033[1;31m|                                                                  |\033[0m",
    "\033[1;31m|                     USE IT AT YOUR OWN RISK                      |\033[0m",
    "\033[1;31m|==================================================================|\033[0m",
    ""};

/**
 * @name Server configuration help strings
 * Help text rendered by `capio_server --genconf` (via RuntimeConfigurationRenderer) and extracted
 * into the generated user manual options page.
 * @{
 */
/// @brief Help text for `capio.root`.
constexpr char CAPIO_SERVER_CONFIG_ROOT_HELP[] =
    "Real directory behind the virtual '/' that applications see as their CAPIO_DIR. File "
    "system streaming keeps its files and commit tokens here, so the directory must exist. "
    "Leave empty to use the CAPIO_DIR of the first file system streaming application; until "
    "then, files stay in memory.";
/// @brief Help text for `capio.metadata_dir`.
constexpr char CAPIO_SERVER_CONFIG_METADATA_DIR_HELP[] =
    "Directory where CAPIO-CL keeps the counters of the on_close:N commit rules. Every server "
    "of a workflow must see the same directory. Leave empty to use capio.root.";
/// @brief Help text for `capio.control.enabled`.
constexpr char CAPIO_SERVER_CONFIG_CONTROL_ENABLED_HELP[] =
    "Start the control service, which a monitor (capio-tools) connects to, to see the server, its "
    "clients, its files, its peers and its configuration, to commit files, and to release clients "
    "that wait. It connects over the 'mtcl' or the 'tailnet' backend, whichever is selected, and "
    "needs capio.control.token. Off: the server lets no monitor in and starts no thread for it.";
/// @brief Help text for `capio.control.tailnet_port`.
constexpr char CAPIO_SERVER_CONFIG_CONTROL_TAILNET_PORT_HELP[] =
    "Port on which the control service listens inside the tailnet ('tailnet' backend), so that "
    "only the nodes of the tailnet reach it. The other backends do not use it.";
/// @brief Help text for `capio.control.token`.
constexpr char CAPIO_SERVER_CONFIG_CONTROL_TOKEN_HELP[] =
    "Token that a monitor sends first, needed when the control service is on. It is a secret: "
    "--print-config shows it, and the 'mtcl' backend does not encrypt it.";
/// @brief Help text for `capio.control.relay_timeout_ms`.
constexpr char CAPIO_SERVER_CONFIG_CONTROL_RELAY_TIMEOUT_HELP[] =
    "Milliseconds that the control service waits for another server to answer a request that it "
    "relays to it.";
/// @brief Help text for `capio.continue_on_error`.
constexpr char CAPIO_SERVER_CONFIG_CONTINUE_ON_ERROR_HELP[] =
    "For debugging only: keep running after a fatal error instead of stopping. Needs a build "
    "with -DCAPIO_LOG=TRUE. What happens after a fatal error is undefined.";
/// @brief Help text for `capio.storage.prefetch_data_size`.
constexpr char CAPIO_SERVER_CONFIG_PREFETCH_DATA_SIZE_HELP[] =
    "Smallest amount of data, in bytes, moved in one transfer between nodes. 0 turns "
    "prefetching off.";
/// @brief Help text for `capio.cache.lines`.
constexpr char CAPIO_SERVER_CONFIG_CACHE_LINES_HELP[] =
    "Number of cache lines shared with each application. Applications must use the same value "
    "in CAPIO_CACHE_LINES.";
/// @brief Help text for `capio.cache.line_size`.
constexpr char CAPIO_SERVER_CONFIG_CACHE_LINE_SIZE_HELP[] =
    "Size of one cache line, in bytes. Applications must use the same value in "
    "CAPIO_CACHE_LINE_SIZE.";
/// @brief Help text for `capio.discovery.selected`.
constexpr char CAPIO_SERVER_CONFIG_DISCOVERY_TYPE_HELP[] =
    "How servers find each other: 'mcast' (UDP multicast), "
    "'fs' (token files in a shared directory) or 'headscale' (the nodes of the "
    "tailnet, only with the 'tailnet' backend). "
    "The settings of each one are in config below.";
/// @brief Help text for `capio.discovery.config.mcast.address`.
constexpr char CAPIO_SERVER_CONFIG_MCAST_ADDRESS_HELP[] =
    "Multicast group used by the 'mcast' discovery.";
/// @brief Help text for `capio.discovery.config.mcast.port`.
constexpr char CAPIO_SERVER_CONFIG_MCAST_PORT_HELP[] = "UDP port used by the 'mcast' discovery.";
/// @brief Help text for `capio.discovery.config.headscale.tag`.
constexpr char CAPIO_SERVER_CONFIG_HEADSCALE_TAG_HELP[] =
    "Optional tag, e.g. 'tag:capio': the 'headscale' discovery connects only to the nodes that "
    "have "
    "it, from their pre-auth key or by hand in Headscale. Empty: it asks every node of the "
    "tailnet, "
    "and stays connected to the servers of the same workflow.";
/// @brief Help text for `capio.backend.config.tailnet.control_url`.
constexpr char CAPIO_SERVER_CONFIG_TAILNET_URL_HELP[] =
    "Base URL of the Headscale server that the 'tailnet' backend joins.";
/// @brief Help text for `capio.backend.config.tailnet.auth_key`.
constexpr char CAPIO_SERVER_CONFIG_TAILNET_AUTH_KEY_HELP[] =
    "Pre-auth key to join the Headscale server ('tailnet' backend). It is a secret: "
    "--print-config shows it. Empty: the server prints a URL to open to add the node.";
/// @brief Help text for `capio.backend.config.tailnet.hostname`.
constexpr char CAPIO_SERVER_CONFIG_TAILNET_HOSTNAME_HELP[] =
    "Name of this server in the tailnet ('tailnet' backend). Empty: the host name of this machine "
    "(its first label, as a valid DNS name), like the node name of the other backends. It must be "
    "unique in the tailnet.";
/// @brief Help text for `capio.backend.config.tailnet.port`.
constexpr char CAPIO_SERVER_CONFIG_TAILNET_PORT_HELP[] =
    "Port on which every server listens inside the tailnet ('tailnet' backend).";
/// @brief Help text for `capio.backend.config.tailnet.state_dir`.
constexpr char CAPIO_SERVER_CONFIG_TAILNET_STATE_DIR_HELP[] =
    "Directory where the servers keep their identities in the tailnet ('tailnet' backend), each in "
    "a private subdirectory with its name, so that servers on a shared file system do not reuse "
    "them. With its identity, a server that logged in by URL does not need to enroll again at the "
    "next start.";
/// @brief Help text for `capio.discovery.config.fs.token_directory`.
constexpr char CAPIO_SERVER_CONFIG_TOKEN_DIRECTORY_HELP[] =
    "Directory, shared by all nodes, where the servers leave their token files ('fs' "
    "discovery).";
/// @brief Help text for `capio.backend.config.mtcl.protocol`.
constexpr char CAPIO_SERVER_CONFIG_MTCL_PROTOCOL_HELP[] =
    "MTCL protocol. See https://github.com/ParaGroup/MTCL for the available ones.";
/// @brief Help text for `capio.backend.config.mtcl.port`.
constexpr char CAPIO_SERVER_CONFIG_MTCL_PORT_HELP[] =
    "Port on which MTCL waits for the other servers.";
/// @brief Help text for `capio.backend.config.mtcl.poll_interval_us`.
constexpr char CAPIO_SERVER_CONFIG_MTCL_POLL_INTERVAL_HELP[] =
    "Microseconds between two MTCL polls. It also sets how often a server announces itself.";
/// @brief Help text for `capio.location.query_timeout_ms`.
constexpr char CAPIO_SERVER_CONFIG_LOCATION_QUERY_TIMEOUT_HELP[] =
    "How long, in milliseconds, a server waits for the other servers to say which of them holds "
    "a file.";
/// @brief Help text for `capio.location.requery_interval_ms`.
constexpr char CAPIO_SERVER_CONFIG_LOCATION_REQUERY_INTERVAL_HELP[] =
    "How often, in milliseconds, a server that waits for a file to be created asks the other "
    "servers again.";
/// @brief Help text for `capio.polling.max_interval_ms`.
constexpr char CAPIO_SERVER_CONFIG_POLL_MAX_INTERVAL_HELP[] =
    "Longest pause, in milliseconds, between two checks of a server that waits for a file, its "
    "data or its commit. The pause starts at 1 ms and doubles up to this. A higher value loads "
    "a shared file system less, and ends long waits later.";
/// @brief Help text for `capiocl.config_path`.
constexpr char CAPIO_SERVER_CONFIG_CL_CONFIG_PATH_HELP[] =
    "CAPIO-CL JSON file that describes the workflow. Leave empty to run without a workflow "
    "description. File names inside it are paths of the virtual file system: 'd/f' and '/d/f' "
    "both mean CAPIO_DIR/d/f.";
/// @brief Help text for `capiocl.resolve_path`.
constexpr char CAPIO_SERVER_CONFIG_CL_RESOLVE_PATH_HELP[] =
    "Directory against which relative names in the CAPIO-CL JSON file are resolved.";
/// @brief Help text for `capiocl.workflow_name`.
constexpr char CAPIO_SERVER_CONFIG_CL_WORKFLOW_NAME_HELP[] =
    "Name of the workflow. When set, it replaces the name in the CAPIO-CL JSON file. When "
    "unset, the name is the one in the JSON file, or CAPIO without a file. Applications must "
    "use the same value in CAPIO_WORKFLOW_NAME.";
/// @brief Help text for `capiocl.store_all_in_memory`.
constexpr char CAPIO_SERVER_CONFIG_CL_STORE_ALL_IN_MEMORY_HELP[] =
    "Keep every file in memory, ignoring the storage policy of the CAPIO-CL JSON file.";
/// @brief Help text for `capiocl.dynamic_api.enabled`.
constexpr char CAPIO_SERVER_CONFIG_CL_DYNAMIC_API_ENABLED_HELP[] =
    "Start the CAPIO-CL API, to change the workflow at runtime instead of reading a JSON file.";
/// @brief Help text for `capiocl.dynamic_api.ip`.
constexpr char CAPIO_SERVER_CONFIG_CL_DYNAMIC_API_IP_HELP[]   = "Multicast group of the API.";
/// @brief Help text for `capiocl.dynamic_api.port`.
constexpr char CAPIO_SERVER_CONFIG_CL_DYNAMIC_API_PORT_HELP[] = "Port of the API.";
/// @brief Help text for `capiocl.monitor.mcast.enabled`.
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_ENABLED_HELP[] =
    "Share commits and file homes with the other CAPIO-CL engines over UDP multicast.";
/// @brief Help text for `capiocl.monitor.mcast.delay_ms`.
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_DELAY_HELP[] =
    "Milliseconds between two operations of the multicast monitor.";
/// @brief Help text for `capiocl.monitor.mcast.commit.ip`.
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_COMMIT_IP_HELP[] =
    "Multicast group for commit messages.";
/// @brief Help text for `capiocl.monitor.mcast.commit.port`.
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_COMMIT_PORT_HELP[] = "Port for commit messages.";
/// @brief Help text for `capiocl.monitor.mcast.homenode.ip`.
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_HOMENODE_IP_HELP[] =
    "Multicast group for file home messages.";
/// @brief Help text for `capiocl.monitor.mcast.homenode.port`.
constexpr char CAPIO_SERVER_CONFIG_CL_MCAST_HOMENODE_PORT_HELP[] = "Port for file home messages.";
/// @brief Help text for `capiocl.monitor.filesystem.enabled`.
constexpr char CAPIO_SERVER_CONFIG_CL_FS_ENABLED_HELP[] =
    "Record commits and file homes as token files next to the files, so that a server that "
    "starts later still finds them. The server turns it on when capio.root is set.";
/// @brief Help text for `capiocl.monitor.filesystem.root`.
constexpr char CAPIO_SERVER_CONFIG_CL_FS_ROOT_HELP[] =
    "Real directory of the virtual '/' for the token files. The server takes it from "
    "capio.root.";
/// @brief Help text for `capiocl.monitor.filesystem.metadata_dir`.
constexpr char CAPIO_SERVER_CONFIG_CL_FS_METADATA_DIR_HELP[] =
    "Directory, shared by all nodes, where this monitor keeps the on_close counters. The server "
    "takes it from capio.metadata_dir, or else capio.root.";
/// @brief Help text for `capio.backend.selected`.
constexpr char CAPIO_SERVER_CONFIG_BACKEND_TYPE_HELP[] =
    "How servers talk to each other: "
#ifdef CAPIO_HAS_MPI
    "'none' (single node), 'mtcl', 'mpi' or 'mpisync'. "
#else
    "'none' (single node) or 'mtcl'. "
#endif
    "'tailnet' (a Headscale virtual network) is also available. "
    "An unknown name falls back to 'none' with a warning. The settings of 'mtcl' "
    "and 'tailnet' "
    "are in config below"
#ifdef CAPIO_HAS_MPI
    "; 'none', 'mpi' and 'mpisync' have none."
#else
    "; 'none' has none."
#endif
    ;

/// @}

/**
 * @name Server configuration section headings and template banners
 * Group titles and header comments used by RuntimeConfigurationRenderer when printing YAML
 * configuration templates.
 * @{
 */
/// @brief Section heading for file and root directory options.
constexpr char CAPIO_SERVER_CONFIG_TITLE_FILES[]     = "Files and directories";
/// @brief Section heading for storage and prefetch options.
constexpr char CAPIO_SERVER_CONFIG_TITLE_STORAGE[]   = "Memory and storage";
/// @brief Section heading for shared client cache options.
constexpr char CAPIO_SERVER_CONFIG_TITLE_CACHE[]     = "Cache shared with the applications";
/// @brief Section heading for peer server discovery options.
constexpr char CAPIO_SERVER_CONFIG_TITLE_DISCOVERY[] = "Finding the other servers";
/// @brief Section heading for inter-server backend options.
constexpr char CAPIO_SERVER_CONFIG_TITLE_BACKEND[]   = "Talking to the other servers";
/// @brief Section heading for file location query/timeout options.
constexpr char CAPIO_SERVER_CONFIG_TITLE_LOCATION[]  = "Locating files across servers";
/// @brief Section heading for polling backoff options.
constexpr char CAPIO_SERVER_CONFIG_TITLE_POLLING[]   = "Waiting for files";
/// @brief Section heading for control service and monitoring options.
constexpr char CAPIO_SERVER_CONFIG_TITLE_CONTROL[]   = "Monitoring the server";
/// @brief Section heading for debugging options.
constexpr char CAPIO_SERVER_CONFIG_TITLE_DEBUG[]     = "Debugging";
/// @brief Section heading for forwarded CAPIO-CL options.
constexpr char CAPIO_SERVER_CONFIG_TITLE_CAPIOCL[]   = "CAPIO-CL";

/// @brief Header comment printed at the top of `capio_server --genconf` YAML output.
constexpr char CAPIO_SERVER_CONFIG_INTRO[] =
    "# CAPIO server configuration\n"
    "#\n"
    "# Start a server with:  capio_server capio.yaml\n"
    "#\n"
    "# Every setting is shown with its default value: keep the ones you want to change and delete\n"
    "# the others. A setting can also be given on the command line, which wins over this file:\n"
    "#   capio_server capio.yaml -o capio.backend.selected=mtcl\n"
    "# Order of precedence, from the weakest: built-in default, environment variable, this file,\n"
    "# command line.\n"
    "# YAML scalar values may reference environment variables as ${ENV_VAR}. Use $${...} for a\n"
    "# literal ${...}.\n";
/// @brief Format string appended to option help text to note its environment variable override.
constexpr char CAPIO_SERVER_CONFIG_ENV_HELP[] =
    "Environment variable: %s (used when the setting is not in this file).";
/// @brief Introductory comment rendered above the `capiocl:` section of `--genconf` templates.
constexpr char CAPIO_SERVER_CONFIG_CAPIOCL_HELP[] =
    "These settings are passed to CAPIO-CL, with the values the CAPIO server gives it. The "
    "commented "
    "ones are chosen by the server: to override one, uncomment it together with the names above "
    "it.";
/// @}

#endif // CAPIO_COMMON_CONSTANTS_HPP
