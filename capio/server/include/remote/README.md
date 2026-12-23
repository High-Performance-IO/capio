# How to add a new backend

To implement a new backend for CAPIO, first create a new backend file inside the
directory `capio/server/include/remote/backend/` (and its sources in
`capio/server/src/`). This file must be included inside the
file `capio/server/include/remote/backend/include.hpp`.

## Class requirement for the new backend.

The newly created backend must extend the class `Backend` (defined in `capio/server/include/remote/backend.hpp`)
and implements its methods. More methods can be implemented, but CAPIO will only use the ones that are defined
into the interface.

## Register a new backend inside capio

Finally, to be able to use the newly created backend, add a static `make` member to the backend class. It owns the
constructor arguments and reads the backend-specific settings from `RuntimeConfiguration`. Then modify the function
`select_backend()`, defined inside `capio/server/include/remote/listener.hpp`, by adding a conditional branch before the
final return statement. The branch compares the backend name with the one chosen by the user and calls the new backend's
`make` member. Keep the constructor available for unit tests that inject test doubles or need explicit settings.

The last thing to do, is to let the user know that your backend actually exists. To do this, change the help of the
option `capio.backend.selected` (`CAPIO_SERVER_CONFIG_BACKEND_TYPE_HELP` in `capio/common/constants.hpp`) to include the
name of your backend. Backend-specific settings go in the option table of `capio/server/src/runtime_configuration.cpp`, under `capio.backend.<name>.*`, so that they are validated and
documented by `capio_server --genconf`.

# File locations

Every CAPIO file has a home: the server that holds it. `HomeNodeService`
(`home_node_service.hpp`) keeps, on each server, a table of the files it has heard of and their
homes, through the communication backend, as ARP keeps a table of addresses:

| request | sent | meaning |
|---|---|---|
| `LOCATION_ANNOUNCE <path>` | to every other server, when a server creates a file | the sender is the home of `path` |
| `LOCATION_FORGET <path>` | to every other server, when the home removes a file | `path` is gone from the sender |
| `LOCATION_QUERY <id> <path>` | to every other server, by one that does not know `path` | who holds `path`? |
| `LOCATION_ANSWER <id> <0 or 1> <path>` | to the server that asked | whether the sender is the home of `path` |

Every server answers a query, so a lookup of a file that no server holds ends as soon as all have
answered. A file has one home, chosen by its CAPIO-CL home node policy: the server of its first producer (`create`), or a
named node (manual). If two servers announce a file they both created, the designated one keeps it, or else the one
whose name sorts first. A server producing a file held elsewhere sends the home what it writes (`WRITE <offset>
<size> <path>` and the data), its closes (`CLOSE <path>`) and its commit on termination (`COMMIT <path>`). Only the home unlinks or renames a file: the other servers send it the request
(`UNLINK <id> <path>`, `RENAME <id> <old size> <old path><new path>`), and its reply answers the client.

While a client is blocked on another server, its request is identified by a number, the `<id>`, which the other server
copies into its reply. `RemoteReplies` (`remote_replies.hpp`) maps each number to the blocked client. If the other server
is not connected, or the MTCL or the tailnet backend loses the connection, the call of the client fails with `EIO`. That server is still
recorded as the home of its files, so later calls also fail until it reconnects.

A server waiting for a file to be created is woken by its announcement, and asks again
every 500 ms in case the announcement was sent before it could receive it, as with MTCL, whose
servers connect as they discover each other. A rename or a migration is a removal followed by a
creation; a `LOCATION_FORGET` removes a path only if the sender is still its recorded home, so it
cannot undo an announcement from the file's new home that arrived first.

Only running servers are asked: a file whose producer and server ended before its readers started
is assumed to have been written to the file system. A new backend needs nothing more for this than
`get_nodes()` and `send_request()`.
