/**
 * @file control.hpp
 * @brief Wire-protocol constants for the server control service consumed by `capio-tools`.
 *
 * Each message is framed with a 4-byte network-byte-order length prefix followed by the payload
 * bytes (except over MTCL, where the backend provides message framing directly). A request is a
 * UTF-8 string of the form `<code> <target> [arguments]`, where `<target>` is `.` for the
 * receiving server or the node name of a peer server to relay the request to. Every reply is a
 * JSON object: `{"ok":true,"node":"<node>","data":...}` on success or
 * `{"ok":false,"node":"<node>","error":"<message>"}` on error.
 */
#ifndef CAPIO_COMMON_CONTROL_HPP
#define CAPIO_COMMON_CONTROL_HPP

#include <cstddef>
#include <cstdint>

/// @brief Protocol version returned in the reply to CAPIO_CONTROL_REQUEST_HELLO.
constexpr int CAPIO_CONTROL_PROTOCOL_VERSION = 1;

/// "<token>": the first request of a connection
constexpr int CAPIO_CONTROL_REQUEST_HELLO   = 0;
/// The backend, discovery, workflow, version and uptime of the server
constexpr int CAPIO_CONTROL_REQUEST_INFO    = 1;
/// The servers this one knows through its backend, and the status of its network
constexpr int CAPIO_CONTROL_REQUEST_PEERS   = 2;
/// The clients that are connected to the server, and the files that they produce
constexpr int CAPIO_CONTROL_REQUEST_CLIENTS = 3;
/// "[<prefix>]": the files that the server holds, and the ones on its file system
constexpr int CAPIO_CONTROL_REQUEST_FILES   = 4;
/// The threads of the server that wait for something or do some work, with their client
constexpr int CAPIO_CONTROL_REQUEST_WAITERS = 5;
/// "[<node> [<rounds>]]": the time of some requests to another server and back
constexpr int CAPIO_CONTROL_REQUEST_PING    = 6;

/// "<node> [<bytes>]": the bandwidth of the link to another server
constexpr int CAPIO_CONTROL_REQUEST_PROBE = 7;

/// "<path>": commit a file that the server has, whose producer does not
constexpr int CAPIO_CONTROL_REQUEST_COMMIT = 8;

/// "<id>": answer the client of a waiter now, as if there were nothing to wait for
constexpr int CAPIO_CONTROL_REQUEST_RELEASE = 9;

/// The clients that connected to the server, also the ones that left, oldest first
constexpr int CAPIO_CONTROL_REQUEST_HISTORY = 10;

/// The resolved configuration of the server, by key, without its secrets
constexpr int CAPIO_CONTROL_REQUEST_CONFIG = 11;

/// "<offset> <count> <path>": the bytes of a file that the server has now, in hexadecimal
constexpr int CAPIO_CONTROL_REQUEST_READ = 12;

/// How the name of a monitor in the tailnet starts: the servers do not try to connect to it
constexpr char CAPIO_MONITOR_HOSTNAME_PREFIX[] = "capio-monitor-";

/// How the name that a monitor gives in the handshake of the MTCL backend starts. A host name has
/// no colon, so no server has such a name. Each message is then the bytes of a frame, without its
/// length
constexpr char CAPIO_CONTROL_MTCL_PREFIX[] = "monitor:";

/// The target of a request for the server that reads it
constexpr char CAPIO_CONTROL_TARGET_SELF[] = ".";

/// The largest frame a server writes
constexpr std::uint32_t CAPIO_CONTROL_MAX_FRAME_SIZE = 64U * 1024U * 1024U;

/// The largest request a connection sends: requests are short, only replies are large
constexpr std::uint32_t CAPIO_CONTROL_MAX_REQUEST_SIZE = 64U * 1024U;

/// The most bytes that a CAPIO_CONTROL_REQUEST_PROBE sends: the server that receives them serves no
/// other server meanwhile
constexpr long CAPIO_CONTROL_MAX_PROBE_SIZE = 64L * 1024L * 1024L;

/// The most files that a CAPIO_CONTROL_REQUEST_FILES lists, of each kind
constexpr std::size_t CAPIO_CONTROL_MAX_LISTED_FILES = 10000;

/// The most bytes that a CAPIO_CONTROL_REQUEST_READ returns
constexpr long CAPIO_CONTROL_MAX_READ_SIZE = 64L * 1024L;

#endif // CAPIO_COMMON_CONTROL_HPP
