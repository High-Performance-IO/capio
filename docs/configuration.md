# Configuration

## Server options

```
capio_server [CONFIG.yaml] [-o KEY=VALUE]... [--genconf] [--print-config]
```

Each setting has a key (`capio.cache.lines`). Its value comes, from lowest to highest priority, from the built-in
default, the environment variable that names it below, `CONFIG.yaml`, and `-o KEY=VALUE`. A YAML file
may nest the names (`capio:` / `cache:` / `lines: 20`) or write them dotted. The settings of a backend or of a
discovery service are a list under `config`, one item per name (`- mtcl:` holds `capio.backend.config.mtcl.*`).
`capio_server --genconf > capio.yaml` prints a template that documents every key with its default, and
`capio_server CONFIG.yaml --print-config` the values a server would run with. An unknown `capio.*` key, a mistyped
value or an out-of-range value stops the server at startup. An unknown `capiocl.*` key is passed to CAPIO-CL, with a
warning.

- `capiocl.config_path`: CAPIO-CL configuration file. Unset: no workflow description.
- `capiocl.workflow_name`: Workflow name (default `CAPIO`, or `CAPIO_WORKFLOW_NAME`).
- `capiocl.store_all_in_memory`: Store all files in memory, regardless of the configuration file.
- `capiocl.dynamic_api.enabled`: Change the CAPIO-CL configuration at runtime through the API, instead of a file.
- `capio.root`: Real directory of the virtual `/` (the `CAPIO_DIR` of the applications), for the files kept on disk
  (default: the `CAPIO_DIR` of the first file system streaming application).
- `capio.metadata_dir`: Counters of `on_close:N`, shared by the servers (default: `capio.root`, or
  `CAPIO_METADATA_DIR`).
- `capio.backend.selected`: Communication backend (see [Backends](#backends)).
- `capio.backend.config.mtcl.protocol`, `.port`, `.poll_interval_us`: MTCL options (see [Backends](#backends)).
- `capio.backend.config.tailnet.control_url`, `.auth_key`, `.hostname`, `.port`, `.state_dir`: `tailnet` options (only if built with `CAPIO_ENABLE_TAILNET`, see
  [Tailnet](tailnet.md)).
- `capio.discovery.selected`: How servers find each other: `mcast` (default), `fs` (token files on a shared
  filesystem) or `headscale` (the node list of a Headscale server, only if built with `CAPIO_ENABLE_TAILNET`).
- `capio.discovery.config.mcast.address`, `.port`: Multicast discovery address and port (default `224.0.0.2`,
  `22334`).
- `capio.discovery.config.fs.token_directory`: Token directory for `fs` discovery (default `.capio_tokens/`).
- `capio.discovery.config.headscale.tag`, `.url`, `.api_key`: Tag of the CAPIO servers (default `tag:` and the
  workflow name, in lower case, e.g. `tag:capio` for `CAPIO`) for `headscale` discovery; optionally, Headscale server and API key to read the node list from its REST API.
- `capio.location.query_timeout_ms`: How long a file lookup waits for the other servers to answer (default 5000).
- `capio.location.requery_interval_ms`: How often a server waiting for a file to be created asks again (default 500).
- `capio.polling.max_interval_ms`: Longest pause between two checks of a server waiting for a file, its data or its
  commit (default 100). The pause starts at 1 ms and doubles up to this.
- `capio.cache.lines`, `.line_size`: Cache lines shared with each application, and their size (`CAPIO_CACHE_LINES`,
  `CAPIO_CACHE_LINE_SIZE`).
- `capio.storage.file_initial_size`, `.prefetch_data_size`: `CAPIO_FILE_INIT_SIZE`, `CAPIO_PREFETCH_DATA_SIZE`.
- `capio.continue_on_error`: Try to keep running after a fatal error. Only for debugging: behaviour is undefined.

The other `capiocl.*` keys (the multicast and file system monitors, the API address) are passed to CAPIO-CL, see the
template.

## Backends

- `none`: Default. No communication between servers.
- `mtcl`: Communication through MTCL.
- `mpi`: Communication through MPI (only if built with MPI).
- `mpisync`: Like `mpi`, but with blocking receives (only if built with MPI).
- `tailnet`: Communication over a private virtual network (only if built with `-DCAPIO_ENABLE_TAILNET=ON`), see
  [Tailnet](#tailnet).

Use the `capio.backend.config.mtcl.*` keys to configure the MTCL backend, for example:

```bash
capio_server -o capio.backend.selected=mtcl -o capio.backend.config.mtcl.protocol=TCP \
  -o capio.backend.config.mtcl.port=7600 -o capio.backend.config.mtcl.poll_interval_us=1000000
```

If omitted, MTCL defaults to `TCP`, port 7600 and a poll interval of 1000000 microseconds. See the
[MTCL repository](https://github.com/ParaGroup/MTCL) for supported protocols and their requirements.

If the server cannot listen on the MTCL port (for example because another process already uses it), it prints an error
and exits instead of starting.

By default, each server advertises its hostname, and the other servers connect to it through that name. On clusters
where the hostname resolves to a slow interface (e.g. a management Ethernet network), set `CAPIO_MTCL_ADVERTISE_HOST`
on each server to the address of the interface to use on that node (e.g. its InfiniBand IP):

```bash
CAPIO_MTCL_ADVERTISE_HOST=10.10.0.12 \
  capio_server -o capiocl.config_path=conf.json -o capio.backend.selected=mtcl
```

The value is specific to each node, so it has to be set separately for every server. Nodes are still identified by
their hostname. All servers must run a CAPIO version that supports this variable, because it changes the format of the
advertised token.

With `capio.discovery.selected=fs`, the token directory must be on a file system shared by all nodes. Each server
publishes its token as `<hostname>.capio`; hidden files in the directory are tokens still being written and are
ignored.

### Tailnet

The `tailnet` backend runs the traffic between servers on a private virtual network that only CAPIO sees: each server
joins your [Headscale](https://github.com/juanfont/headscale) as a userspace WireGuard node (through
[libtailscale](https://github.com/tailscale/libtailscale)), with no root, no TUN device and no system-wide Tailscale.
Servers find each other through the node list of Headscale (`capio.discovery.selected=headscale`).

It is **not built by default**: configure with `-DCAPIO_ENABLE_TAILNET=ON` (needs libcurl, and Go to build
libtailscale). Without it, the keys of this section are accepted and ignored, and asking for the `tailnet` backend
or the `headscale` discovery gives a warning and falls back (to `none`, and to `fs`).

- `capio.backend.config.tailnet.control_url`, `.auth_key`, `.hostname`, `.port`, `.state_dir`: URL of Headscale, the
  pre-auth key to join it, name of this server in the tailnet (default: the host name of the machine, as for the other
  backends), port on which every server listens (default 7601), and where the node keeps its state.
- `capio.discovery.config.headscale.tag`: tag of the nodes that are CAPIO servers (default `tag:` and the name of the
  workflow, in lower case). The nodes get it from their pre-auth key, or by hand in Headscale. No key is needed for the discovery: each
  server asks its own tailnet node for its peers.
- `auth_key` is optional too: without it, the server prints a URL to open to add the node (see [Tailnet](tailnet.md)).
- `capio.discovery.config.headscale.url`, `.api_key`: optional, to read the node list from the REST API of Headscale
  instead.
- `auth_key` and `api_key` are secrets: they can also be given as `CAPIO_TAILNET_AUTHKEY` and
  `CAPIO_HEADSCALE_API_KEY` (the file wins), and `--print-config` shows them.

See [Tailnet](tailnet.md) for how to deploy Headscale on a machine with a public IP, and how to run the servers.

## Environment variables

### Server and application

- `CAPIO_WORKFLOW_NAME`: Must match the `"name"` field of the configuration file (default `CAPIO`).
- `CAPIO_CACHE_LINES`: Number of cache lines between application and server (default: 10).
- `CAPIO_CACHE_LINE_SIZE`: Size of a cache line, in bytes (default: 256KB).
- `CALF_LOG_DIR`: Directory for log files (default: `./capio_logs`). Needs `CAPIO_LOG`.
- `CALF_LOG_PREFIX`: Log file name prefix. Needs `CAPIO_LOG`.

### Server only

- `CAPIO_METADATA_DIR`: Counters of `on_close:N`, shared by the servers (default: the directory of `capio.root`).
- `CAPIO_FILE_INIT_SIZE`: Bytes preallocated for each new file (default: 4GB).
- `CAPIO_PREFETCH_DATA_SIZE`: If set, data transfers between servers are at least this many bytes.
- `CAPIO_TAILNET_AUTHKEY`, `CAPIO_HEADSCALE_API_KEY`: Pre-auth key of the `tailnet` backend and API key of the
  `headscale` discovery (see [Tailnet](#tailnet)).
- `CAPIO_MTCL_ADVERTISE_HOST`: Address the other servers use to reach this one with the `mtcl` backend (default: the
  hostname). See [Backends](#backends).

### Application only

- `CAPIO_DIR`: CAPIO mount point of the application, the `/` of the server.
- `CAPIO_APP_NAME`: Must match the `"name"` of the step in the configuration `IO_Graph` (default `default_app`).
