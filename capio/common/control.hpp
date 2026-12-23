#ifndef CAPIO_COMMON_CONTROL_HPP
#define CAPIO_COMMON_CONTROL_HPP

#include <cstddef>
#include <cstdint>

/*
 * The control protocol of a server, which a monitor (capio-tools) speaks to watch and steer it.
 *
 * Each message is a frame: its length, 4 bytes in network order, then its bytes. A request is the
 * text "<code> <target> <arguments>", where <target> is "." (or the node name of the server) for
 * the server that reads it, or the node name of another server, to which the request is relayed
 * over the backend. A path is the last argument, so it may hold spaces. A reply is a JSON object:
 * {"ok":true,"node":"<node>","data":...} or {"ok":false,"node":"<node>","error":"<message>"}.
 */

/// The version of the protocol, in the reply to CAPIO_CONTROL_REQUEST_HELLO
constexpr int CAPIO_CONTROL_PROTOCOL_VERSION = 1;

/// "<token>": the first request of a connection that needs the token of the server
constexpr int CAPIO_CONTROL_REQUEST_HELLO   = 0;
/// The node, backend, discovery, workflow, version and uptime of the server
constexpr int CAPIO_CONTROL_REQUEST_INFO    = 1;
/// The servers this one knows through its backend, and the status of its network
constexpr int CAPIO_CONTROL_REQUEST_PEERS   = 2;
/// The clients of the server: thread, process, app and the files each produces
constexpr int CAPIO_CONTROL_REQUEST_CLIENTS = 3;
/// "[prefix]": the files the server holds (memory variant) or that are open on it (FS variant)
constexpr int CAPIO_CONTROL_REQUEST_FILES   = 4;
/// The threads of the server that wait (waiters) or work (tasks), with their client
constexpr int CAPIO_CONTROL_REQUEST_WAITERS = 5;
/// "[node]": the round trip to @c node over the backend; without a node, the server answers
constexpr int CAPIO_CONTROL_REQUEST_PING    = 6;
/// "[node bytes]": send @c bytes to @c node over the backend and time it; without them, the
/// server answers with the size of the payload that came with the request
constexpr int CAPIO_CONTROL_REQUEST_PROBE   = 7;
/// "<path>": commit the file now, which wakes the threads that wait for its commit or its data
constexpr int CAPIO_CONTROL_REQUEST_COMMIT  = 8;
/// "<waiter id>": answer the client of a waiter now, as the server does when the wait is not
/// needed (a missing file, the end of the data); what the waiter answers later is dropped
constexpr int CAPIO_CONTROL_REQUEST_RELEASE = 9;

/// The clients that connected to the server, with what they are, and when they left
constexpr int CAPIO_CONTROL_REQUEST_HISTORY = 10;
/// The resolved configuration of the server, by key, without its secrets
constexpr int CAPIO_CONTROL_REQUEST_CONFIG  = 11;

/// "<offset> <count> <path>": the bytes of a file that the server holds now, in hexadecimal. It
/// never waits for the ones that are not there
constexpr int CAPIO_CONTROL_REQUEST_READ = 12;

/// The number of control requests
constexpr int CAPIO_CONTROL_NR_REQUESTS = 13;

/// How the name of a monitor in the tailnet starts: the servers do not try to connect to it
constexpr char CAPIO_MONITOR_HOSTNAME_PREFIX[] = "capio-monitor-";

/// How the name that a monitor gives in the handshake of the MTCL backend starts. A host name has
/// no colon, so no server has such a name. Each message is then the bytes of a frame, without its
/// length
constexpr char CAPIO_CONTROL_MTCL_PREFIX[] = "monitor:";

/// The target of a request for the server that reads it
constexpr char CAPIO_CONTROL_TARGET_SELF[] = ".";

/// The largest frame a server reads or writes
constexpr std::uint32_t CAPIO_CONTROL_MAX_FRAME_SIZE = 64U * 1024U * 1024U;

/// The largest request a connection sends: requests are short, only replies are large
constexpr std::uint32_t CAPIO_CONTROL_MAX_REQUEST_SIZE = 64U * 1024U;

/// The largest payload of a CAPIO_CONTROL_REQUEST_PROBE
constexpr long CAPIO_CONTROL_MAX_PROBE_SIZE = 256L * 1024L * 1024L;

/// The most files a CAPIO_CONTROL_REQUEST_FILES lists
constexpr std::size_t CAPIO_CONTROL_MAX_LISTED_FILES = 10000;

/// The most bytes a CAPIO_CONTROL_REQUEST_READ returns
constexpr long CAPIO_CONTROL_MAX_READ_SIZE = 64L * 1024L;

#endif // CAPIO_COMMON_CONTROL_HPP
