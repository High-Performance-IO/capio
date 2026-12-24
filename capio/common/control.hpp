#ifndef CAPIO_COMMON_CONTROL_HPP
#define CAPIO_COMMON_CONTROL_HPP

#include <cstdint>

/*
 * The control protocol of a server, which a monitor (capio-tools) speaks to watch it.
 *
 * Each message is a frame: its length, 4 bytes in network order, then its bytes. A request is the
 * text "<code> <target> <arguments>", where <target> is "." for the server that reads it, or
 * the node name of another server, to which it relays the request over its backend. A reply
 * is a JSON object: {"ok":true,"node":"<node>","data":...} or
 * {"ok":false,"node":"<node>","error":"<message>"}.
 */

/// The version of the protocol, in the reply to CAPIO_CONTROL_REQUEST_HELLO
constexpr int CAPIO_CONTROL_PROTOCOL_VERSION = 1;

/// "<token>": the first request of a connection
constexpr int CAPIO_CONTROL_REQUEST_HELLO   = 0;
/// The backend, discovery, workflow, version and uptime of the server
constexpr int CAPIO_CONTROL_REQUEST_INFO    = 1;
/// The servers this one knows through its backend, and the status of its network
constexpr int CAPIO_CONTROL_REQUEST_PEERS   = 2;
/// The clients that are connected to the server, and the files that they produce
constexpr int CAPIO_CONTROL_REQUEST_CLIENTS = 3;
/// "[<node> [<rounds>]]": the time of some requests to another server and back
constexpr int CAPIO_CONTROL_REQUEST_PING    = 6;

/// "<node> [<bytes>]": the bandwidth of the link to another server
constexpr int CAPIO_CONTROL_REQUEST_PROBE = 7;

/// The clients that connected to the server, also the ones that left, oldest first
constexpr int CAPIO_CONTROL_REQUEST_HISTORY = 10;

/// The resolved configuration of the server, by key, without its secrets
constexpr int CAPIO_CONTROL_REQUEST_CONFIG = 11;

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

#endif // CAPIO_COMMON_CONTROL_HPP
