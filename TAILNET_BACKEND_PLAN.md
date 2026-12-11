# Plan: Headscale-backed private VPN backend for CAPIO

Handoff from a planning chat. Nothing has been implemented. Read this, then draft the implementation.

## Goal

Run CAPIO server-to-server traffic over a private virtual network that only CAPIO sees:

- The control plane is a self-hosted **Headscale** instance (the user hosts it).
- The data plane is WireGuard in **userspace**: no root, no TUN device, no system-wide `tailscaled`.
- Target use is edge computing over a virtual topology: nodes behind NAT and firewalls, across sites.
- Integration is in C++ inside `capio_server`.

## What I found in the repo (High-Performance-IO/capio, shallow clone at planning time)

- One `capio_server` runs per node. Backends live in `capio/server/src/*_backend.cpp` and `capio/server/include/remote/backend/*.hpp`.
- Existing backends: `none`, `mtcl`, `mpi` and `mpisync`. The base class is in `remote/backend.hpp`. Selection is by the config key `capio.backend.selected`.
- Backend interface (see `none_backend.cpp` and `mtcl_backend.cpp`):
  - `read_next_request()`
  - `handshake_servers()`
  - `get_nodes()`
  - `send_request(msg, len, target)`
  - `send_file(msg, len, shm, nbytes, target)`
  - `recv_file(shm, bytes_expected, source)`
  - `max_file_transfer_size()`
  - `connect_to(target_token)`
- `MTCLBackend` frames messages as a 17-byte header, then the request bytes, then the file bytes:
  - header = 1 byte type (1 = request, 2 = request with file), 8 bytes request size (big-endian), 8 bytes file size (big-endian)
  - file payloads are capped at 4 GB
  - `CAPIO_SERVER_REQUEST_MAX_SIZE` bounds the request part
- MTCL deadlock hazard: two servers sending each other frames larger than the TCP buffers at the same time. `MTCLBackend::receive_frame` avoids this by polling receives and pending sends together. **A tailnet backend must solve the same problem.** This is the main implementation risk.
- Discovery is separate from the backend (`remote/discovery.hpp`, with `fs` and `multicast` implementations). It feeds peer tokens to `backend->connect_to()`.
- MTCL token format: `PROTO:address:port|hostname`. Nodes are identified by hostname. The side whose `node_name` sorts lower initiates the connection (see `connect_to`).
- Config is declared in `src/runtime_configuration.cpp` (keys like `capio.backend.config.mtcl.port`) with help strings in `common/constants.hpp`, and documented in `docs/configuration.md`.
- Build: CMake, C++17. External deps are handled by `capio_fetch_server_deps()` (MTCL, yaml-cpp, CAPIO-CL). MPI is optional and conditionally compiled via `CAPIO_HAS_MPI`. `-Werror` is on.
- Unit tests for the server are in `capio/tests/unit/server` (see `connect_recording_backend.hpp`).

## Design decision and reasoning

1. **Headscale has no C++ library.** Its own API is gRPC, with a REST gateway. That is only a management API (users, pre-auth keys, nodes, routes). It does not carry traffic.
2. **A system-wide tailnet does not meet "only CAPIO sees it".** It would need `tailscaled` and root, and it would be visible to the whole machine. The initial idea of a discovery type plus `CAPIO_MTCL_ADVERTISE_HOST` was dropped for that reason.
3. **Use libtailscale** (Tailscale's embedded client, the `tsnet` C API; check the upstream repo for current status):
   - It runs WireGuard and a TCP/IP stack inside the process (userspace netstack).
   - `tailscale_set_control_url()` points it at Headscale.
   - `tailscale_set_authkey()` enrolls with a pre-auth key.
   - `tailscale_up()`, `tailscale_listen()` and `tailscale_connect()` give connection handles.
   - NAT traversal, DERP relay fallback and MagicDNS come for free.
   - Plain WireGuard libraries (boringtun, wireguard-go) cannot enroll against Headscale, because Headscale speaks Tailscale's control protocol. That is why libtailscale is the practical route.
4. **It must be a new backend, not an MTCL transport.** MTCL works on kernel sockets and cannot use tsnet connections. So add `TailnetBackend : Backend`, reusing MTCL's frame layout over tsnet connections.
5. **Discovery options:**
   - (a) MagicDNS naming convention, such as `capio-<workflow>-<hostname>`, with each server listening on a fixed port.
   - (b) Headscale gRPC `ListNodes`, generating C++ stubs from Headscale's `.proto` files (location not verified; pin them to the user's Headscale version).
   - Start with (a), which has no gRPC dependency. Add (b) only if needed.
   - Keep node identification by hostname, as the rest of CAPIO assumes.

## Proposed implementation steps

1. **Spike first.** A standalone program, outside the CAPIO tree:
   - Two processes join the user's Headscale with an ephemeral pre-auth key.
   - One listens, the other connects, and they exchange one MTCL-style frame and a multi-MB payload in both directions at once.
   - This validates the libtailscale API, the build with a Go toolchain, and large simultaneous sends.
2. **`TailnetBackend`** in `capio/server/include/remote/backend/tailnet.hpp` and `capio/server/src/tailnet_backend.cpp`:
   - One tsnet server per process.
   - A listener thread that accepts connections.
   - A per-peer connection map, as in `MTCLBackend`.
   - A hostname handshake as in `connect_to`.
   - Non-blocking, interleaved send and receive progress to avoid the deadlock above.
   - Enforce the same frame limits as MTCL.
3. **Config keys** (follow the existing pattern in `runtime_configuration.cpp` and `constants.hpp`):
   - `capio.backend.selected=tailnet`
   - `capio.backend.config.tailnet.control_url`
   - `capio.backend.config.tailnet.authkey` (also read from an env var, never log it)
   - `capio.backend.config.tailnet.hostname`
   - `capio.backend.config.tailnet.port`
   - `capio.backend.config.tailnet.state_dir`
4. **Build.** Add the option `CAPIO_ENABLE_TAILNET` (default off). It builds libtailscale (needs Go) or finds it, links it, and defines `CAPIO_HAS_TAILNET`, mirroring the MPI handling in `capio/server/CMakeLists.txt` and `backend/include.hpp`.
5. **Wire it into `select_backend`** and into `docs/configuration.md`.
6. **Tests.** Unit tests with a fake transport, in the style of the recording-backend tests. An optional integration test against a local Headscale (docker) in CI.
7. **Later, optional:** pre-auth key provisioning through the Headscale gRPC API.

## Caveats to keep in mind

- **Throughput.** Userspace netstack is slower than kernel WireGuard (expect a few Gbps at best). Fine for edge links. Keep `mtcl` for on-site fast fabric (InfiniBand etc.).
- **libtailscale maturity.** It is less polished than the Go library. Verify its current state and API before depending on it.
- **Security and ACLs.** Use ephemeral, tagged, reusable pre-auth keys, and a Headscale ACL that lets only CAPIO nodes talk to each other. Keep the API key and auth key out of logs.
- **Hostnames.** Headscale node names and CAPIO's `gethostname()`-based node names must be consistent.
- **Assumptions.** All servers use the same port, and nodes can reach the Headscale URL.
- **Process model.** One tsnet instance per server process. The POSIX client libraries (`LD_PRELOAD`) are not affected.

## Out of scope

- Enrolling or running a system-wide Tailscale on nodes.
- Changing the CAPIO-CL semantics or the client libraries.

---

# Status and next steps (2026-12-11, end of day)

## Where things are

- Branch `feature/tailnet-backend` is pushed (no PR). Two pieces, to be split into two PRs later:
  1. Headscale **discovery** (`headscale_discovery_service.cpp`, `discovery/headscale.hpp`), first commit `b650cd3`.
  2. **Tailnet backend** (`tailnet_backend.cpp`, `tailnet_libtailscale.cpp`, `backend/tailnet.hpp`), second commit `044d369`.
  Later commits gate everything behind `-DCAPIO_ENABLE_TAILNET=ON`, add logs/tests/docs, default the name to the host name,
  discover by tag (`tag:capio`) and read the two keys from the YAML.
- 26 unit tests (`Tailnet*`, `Headscale*`) pass in a container with Go. Verified end to end with a real Headscale v0.29.8
  (two `capio_server` in Docker, real libtailscale). You confirmed it works on the real nodes.
- Guide: `docs/tailnet.md`. Template config: `capio-tailnet.yaml` (untracked, contains real keys: never commit it).
- Untracked `.capio_tailnet/` in the repo root is a node state dir with its private key: never commit it either.
- Headscale host (`~/headscale` on the home server, hostname kept out of the repo): `config.yaml` and `policy.hujson` are in place (backup `config.yaml.bak-20261211`).
  The cluster network resets TLS for the `<name>.hopto.org` name (SNI filtering) but lets `<ip-with-dashes>.sslip.io` through. The move
  to that name (server_url, tls_letsencrypt_hostname, then `control_url`/`url` in the CAPIO configs) was explained but I do
  not know if it was done: check first.

## Problem to solve tomorrow: pulling up Headscale is a bad experience

What went wrong in practice, in order of pain:

1. **Hand-editing the 500-line `config-example.yaml`.** Wrong scheme (`http://`, DERP needs https), a typo in the hostname, a
   key with the wrong indentation (invalid YAML), a missing `policy.path`, Tailscale's public DERP map left on.
2. **Many moving parts and non-obvious syntax:** `docker` permissions, `preauthkeys create --user` wants the numeric ID,
   `tagOwners` wants `"capio@"`, the key must carry `--tags tag:capio`, the policy must be reloaded with SIGHUP.
3. **Two different secrets** (pre-auth key and API key) that look alike; they were swapped in the template (`hskey-api-` in
   `auth_key`), which gives a confusing "invalid pre auth key".
4. **Network surprises:** dynamic-DNS name blocked by the cluster (TLS reset by SNI, only visible with `curl -v`), port 80
   must be public for Let's Encrypt and renewal, router forwards, hairpin NAT.
5. **Build surprises on the nodes:** Go >= 1.27.4 needed, libcurl, protobuf compiled from source (OOM-killed the node and hung it),
   `go` not on CLion's PATH, flag typos (`=ON:`).
6. **Silent failures:** `tailscale_up` has no timeout, so a node that cannot reach Headscale just hangs with no message.
7. Cosmetic: a burst of `Ignoring invalid remote request code: -1` on shutdown (the `while (true)` in
   `capio_remote_listener`, same with MTCL).

## Ideas, by value for effort

- **A. Remove the API key and libcurl.** Discover peers from the local tsnet node instead of Headscale's REST API:
  `tailscale_status_json()` (in `tailscale.h`) returns the peer list (hostnames, tags, online). One key instead of two, no
  libcurl, no REST exposure, and it works with any Tailscale control server. Check the JSON field names against a real
  node first, and that peers with the tag are visible under the ACL (they are in the test policy).
- **B. Fail loudly and explain.** Login timeout (60 s, cancel with `tailscale_close`, which the header documents for
  `tailscale_up`), and a preflight (`--check-tailnet` or run before login) that tests: DNS, TCP, TLS with name (reset vs alert),
  `/health`, clock skew, and key shape (`hskey-auth-` vs `hskey-api-`). Print the likely cause for each failure.
- **C. A Headscale deploy kit in the repo** (`deploy/headscale/`): `docker-compose.yml`, a config template filled by a script
  from three inputs (domain, public IP, email), the policy, and `bootstrap.sh` that creates the user, a tagged ephemeral
  reusable pre-auth key (and the API key if A is not done) and prints a ready-to-paste `capio.yaml`. Validate the generated
  config with `headscale configtest` (a CI job can do it, the image is public).
- **D. Make building on nodes easy.** Prebuilt static binary or container image from CI so nodes need no Go/libcurl/protobuf
  build; otherwise document `apt install libprotobuf-dev protobuf-compiler libcurl4-openssl-dev`, swap and `-j1`.
- **E. Cheap config validation:** reject a key starting with `hskey-api-` in `auth_key` (and the reverse) with a clear message.
- **F. Shutdown loop:** stop `capio_remote_listener` on an empty request instead of spinning (check the MPI backends first).
- **G. CI:** a job with `CAPIO_ENABLE_TAILNET=ON` and `CAPIO_TAILNET_LIBTAILSCALE=OFF` so the 26 tests run on every PR; optionally a
  Headscale-in-Docker integration test (the recipe is in `docs/tailnet.md` and was used by hand today).

## Still untested

- Real NAT traversal and the DERP relay (all tests ran on one Docker network, or on the same LAN).
- Let's Encrypt for an `sslip.io` name; renewal over port 80 (the certificate expires 2027-03-11); the reverse-proxy variant.
- Large transfers over a real tsnet connection (only the hello frames and the fake transport were exercised end to end).
- Security: keys are in the YAML and shown by `--print-config` (you will handle this later).
