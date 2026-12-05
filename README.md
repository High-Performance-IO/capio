# CAPIO: Cross-Application Programmable I/O

CAPIO is a middleware aimed at injecting streaming capabilities into workflow steps without changing the application
codebase. It has been proven to work with C/C++ binaries, Fortran, Java, Python, and Bash.

[![codecov](https://codecov.io/gh/High-Performance-IO/capio/graph/badge.svg?token=6ATRB5VJO3)](https://codecov.io/gh/High-Performance-IO/capio)
![CI-Tests](https://github.com/High-Performance-IO/capio/actions/workflows/ci-tests.yaml/badge.svg)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://raw.githubusercontent.com/High-Performance-IO/capio/master/LICENSE)

> [!TIP]
> MPI is optional. CAPIO servers can communicate through MTCL, or run with no backend at all to only coordinate I/O
> operations between workflow steps on a single node.

Supported architectures:

- ![x86_64](https://img.shields.io/badge/x86__64_/_amd64-supported-50C878.svg)
- ![ARM64](https://img.shields.io/badge/ARM64_/_aarch64-supported-50C878.svg)
- ![RISC-V](https://img.shields.io/badge/RISC--V_(riscv64)-in_progress-orange.svg)

## Contents

- [How it works](#how-it-works)
- [Installation](#installation)
- [Using CAPIO](#using-capio)
- [Server options](#server-options)
- [Environment variables](#environment-variables)
- [Upgrading from CAPIO 1.0](#upgrading-from-capio-10)
- [Known limitations](#known-limitations)
- [Development](#development)

## How it works

A CAPIO deployment has three parts:

- **`capio_server`**, one per node. It tracks the files of the workflow, and talks to the servers of the other nodes.
- **An interception library**, preloaded into each application with `LD_PRELOAD`. It catches the system calls on the
  files below the directory named by `CAPIO_DIR`, and leaves every other call to the kernel.
- **A [CAPIO-CL](https://github.com/High-Performance-IO/CAPIO-CL) configuration file**, which says which step produces
  and consumes each file, and when the data of a file can be consumed.

There are two interception libraries, for two ways of streaming:

| Library                | Where the files of `CAPIO_DIR` are | Requirements                                          |
|------------------------|------------------------------------|-------------------------------------------------------|
| `libcapio_posix.so`    | In the memory of the servers       | None: `CAPIO_DIR` does not even have to exist         |
| `libcapio_posix_fs.so` | On the file system                 | `CAPIO_DIR` exists, on a file system the nodes share  |

With the first one CAPIO moves the data, while with the second one it only coordinates who waits for what. A workflow
uses one of the two, see [Streaming through the file system](#streaming-through-the-file-system).

## Installation

### Spack

CAPIO is available through the High Performance IO Spack repository. See
[High-Performance-IO/hpio-spack](https://github.com/High-Performance-IO/hpio-spack) for instructions.

### Docker

Each release (but not pre-releases) is published as [`alphaunito/capio`](https://hub.docker.com/r/alphaunito/capio),
tagged with its version and `latest`, for x86_64 and ARM64. The image has the server and the libraries installed in `/usr/local`, and starts
an SSH server by default. To build it from a checkout:

```bash
docker build -t capio .
```

### Build from source

#### Requirements

- Linux
- `cmake >= 3.15`, `git`, `pkg-config` and a build tool such as `make` or `ninja`
- A `C++17` (or newer) compiler. CI tests GCC 12–16 and Clang 13–23, on x86_64 and ARM64
- `pthreads`
- Optionally, MPI. When CMake finds it, CAPIO builds the `mpi` and `mpisync` server backends. Otherwise CAPIO builds
  without MPI support, and the `mtcl` backend remains available

#### Dependencies

The following dependencies are fetched and built by CMake, so the first configuration needs network access:

| Dependency | Used for |
|------------|----------|
| [CAPIO-CL](https://github.com/High-Performance-IO/CAPIO-CL) | Parsing configuration files and enforcing streaming rules |
| [CALF](https://github.com/High-Performance-IO/calf) | Logging and command line output |
| [alpha-unito/syscall_intercept](https://github.com/alpha-unito/syscall_intercept) | Intercepting system calls (a fork of `pmem/syscall_intercept` with aarch64 support) |
| [ParaGroup/MTCL](https://github.com/ParaGroup/MTCL) | Multi-protocol communication between servers |
| [yaml-cpp](https://github.com/jbeder/yaml-cpp) | Reading the server configuration file |
| [GoogleTest](https://github.com/google/googletest) | Tests only |

A dependency that is already installed where CMake looks for it (for example through Spack, or with
`-DCMAKE_PREFIX_PATH=<prefix>`) is used instead of being fetched. CMake prints a `Using pre-installed ...` line for
each one.

#### Compile and install

```bash
git clone https://github.com/High-Performance-IO/capio.git capio && cd capio
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
sudo cmake --install build
sudo ldconfig
```

To install without root, add `--prefix <dir>` to the install command, then add `<dir>/bin` to `PATH` and the library
directory (`<dir>/lib` or `<dir>/lib64`) to `LD_LIBRARY_PATH`.

#### CMake options

| Option                                     | Default | Description                                                  |
|--------------------------------------------|---------|--------------------------------------------------------------|
| `-DCAPIO_LOG=TRUE`                         | `FALSE` | Enable logging. Only takes effect in `Debug` builds          |
| `-DCAPIO_BUILD_TESTS=TRUE`                 | `FALSE` | Build the test suite                                         |
| `-DCAPIO_BUILD_SERVER=FALSE`               | `TRUE`  | Skip building `capio_server`                                 |
| `-DCAPIO_BUILD_POSIX=FALSE`                | `TRUE`  | Skip building the interception libraries                     |
| `-DCAPIO_MEMORY_CHECKS=<full\|fast\|none>` | `full`  | How the server checks node memory before allocating buffers  |
| `-DCAPIO_SANITIZERS=address,undefined`     | empty   | Build the server and the unit tests with these sanitizers    |
| `-DENABLE_COVERAGE=TRUE`                   | `FALSE` | Collect code coverage. Only takes effect in `Debug` builds   |

If a requested file buffer is larger than the memory reported by `CAPIO_MEMORY_CHECKS`, the allocation is capped to
that memory, and a warning is printed when it is less than 10% of the requested size:

- `full`: reads `MemAvailable` from `/proc/meminfo` (free memory plus reclaimable cache). This is the only way to know
  the memory that is actually allocatable.
- `fast`: reads only the free memory with `sysconf`, without file I/O. It ignores reclaimable cache, so allocations
  may be capped more than needed.
- `none`: disables the check.

## Using CAPIO

You don't need to modify your application code. Just follow these steps.

### 1. Write a configuration file

Write a CAPIO-CL configuration file to inject streaming into your workflow. Refer to the
[CAPIO-CL repository](https://github.com/High-Performance-IO/CAPIO-CL) and the
[CAPIO-CL docs](https://capio.hpc4ai.it/docs/coord-language/) for details. A minimal example, `conf.json`:

```json
{
  "name": "my_workflow",
  "IO_Graph": [
    {
      "name": "writer",
      "input_stream": [],
      "output_stream": ["file0.dat", "file1.dat"],
      "streaming": [
        { "name": ["file0.dat"], "committed": "on_close" },
        { "name": ["file1.dat"], "committed": "on_termination" }
      ]
    },
    {
      "name": "reader",
      "input_stream": ["file0.dat", "file1.dat"],
      "output_stream": []
    }
  ]
}
```

Here `reader` can read `file0.dat` as soon as `writer` closes it, and `file1.dat` once `writer` terminates.

### 2. Launch the CAPIO servers

Start one server per node. Put the settings in a YAML file, for example `capio.yaml`:

```yaml
capiocl:
  config_path: conf.json   # the CAPIO-CL file of step 1
capio:
  backend:
    selected: mtcl         # only to use several nodes, see Backends
```

and start the server with it:

```bash
capio_server capio.yaml
```

`capio_server --genconf > capio.yaml` writes a template that documents every setting. A single setting can also be
given on the command line, without a file: `capio_server -o capiocl.config_path=conf.json`.

The server does not use `CAPIO_DIR`. It sees a virtual file system whose `/` is the `CAPIO_DIR` of the applications:
the file `CAPIO_DIR/d/f` is `/d/f` to the server, whatever directory `CAPIO_DIR` is on each node. The names in the
configuration file are paths of that virtual file system too: `d/f` and `/d/f` both mean `CAPIO_DIR/d/f`.

`CAPIO_DIR` is an empty mount point: files already in that directory are ignored, and with `libcapio_posix.so` the
directory does not even have to exist. A server keeps files on disk (those the configuration does not keep in memory,
and every file of file system streaming) only once it knows the real directory behind `/`: the one given with
`capio.root`, or else the `CAPIO_DIR` of its first `libcapio_posix_fs.so` application. Without it, every file stays in
memory.

All the settings are described in [Server options](#server-options). To start a server without a CAPIO-CL
configuration file, leave `capiocl.config_path` unset.

### 3. Launch your applications

Set the environment variables and preload the interception library:

```bash
CAPIO_DIR=your_capiodir          \
CAPIO_WORKFLOW_NAME=my_workflow  \
CAPIO_APP_NAME=writer            \
LD_PRELOAD=libcapio_posix.so     \
./your_app <args>
```

> [!WARNING]
> If `CAPIO_DIR` is not set, the application runs without CAPIO intercepting its system calls. If
> `CAPIO_WORKFLOW_NAME` and `CAPIO_APP_NAME` are not set, they default to `CAPIO` and `default_app`, which will not
> match the steps described in your CAPIO-CL configuration file.

> [!NOTE]
> Opening a file that does not exist yet without `O_CREAT` blocks until another step creates it. If the opening step is
> the file's producer (the file is in its `output_stream`), the open fails with `ENOENT` instead, since no other step
> would create the file.

To shut down a server, send it `SIGTERM` or `SIGINT` (e.g. `killall capio_server`). The server releases its resources
and exits.

### Streaming through the file system

`libcapio_posix.so` keeps the files of `CAPIO_DIR` in memory, while `libcapio_posix_fs.so` leaves them on the file
system and only coordinates who waits for what. Preload one or the other for the whole workflow, as they cannot be
mixed (the server refuses a process that uses the other one), and keep the inputs of the workflow outside
`CAPIO_DIR`, which is a working directory.

File system streaming needs `CAPIO_DIR` to exist, on a file system that the nodes share. Each server streams through
one directory: its `capio.root` if given, else the `CAPIO_DIR` of its first `libcapio_posix_fs.so` process (the server
prints a warning). It refuses a `libcapio_posix_fs.so` process whose `CAPIO_DIR` is another directory. The commit tokens
and, by default, the `on_close:N` counters are kept in that directory.

## Server options

```
capio_server [CONFIG.yaml] [-o KEY=VALUE]... [--genconf] [--print-config]
```

Each setting has a key (`capio.cache.lines`). Its value comes, from lowest to highest priority, from the built-in
default, the environment variable that names it in the table below, `CONFIG.yaml`, and `-o KEY=VALUE`. A YAML file
may nest the names (`capio:` / `cache:` / `lines: 20`) or write them dotted. The settings of a backend or of a
discovery service are a list under `config`, one item per name (`- mtcl:` holds `capio.backend.config.mtcl.*`).
`capio_server --genconf > capio.yaml` prints a template that documents every key with its default, and
`capio_server CONFIG.yaml --print-config` the values a server would run with. An unknown `capio.*` key, a mistyped
value or an out-of-range value stops the server at startup. An unknown `capiocl.*` key is passed to CAPIO-CL, with a
warning.

| Key                                   | Description                                                                         |
|---------------------------------------|-------------------------------------------------------------------------------------|
| `capiocl.config_path`                 | CAPIO-CL configuration file. Unset: no workflow description                         |
| `capiocl.workflow_name`               | Workflow name (default `CAPIO`, or `CAPIO_WORKFLOW_NAME`)                           |
| `capiocl.store_all_in_memory`         | Store all files in memory, regardless of the configuration file                     |
| `capiocl.dynamic_api.enabled`         | Change the CAPIO-CL configuration at runtime through the API, instead of a file     |
| `capio.root`                          | Real directory of the virtual `/` (the `CAPIO_DIR` of the applications), for the files kept on disk (default: the `CAPIO_DIR` of the first file system streaming application) |
| `capio.metadata_dir`                  | Counters of `on_close:N`, shared by the servers (default: `capio.root`, or `CAPIO_METADATA_DIR`) |
| `capio.backend.selected`              | Communication backend (see [Backends](#backends))                                   |
| `capio.backend.config.mtcl.protocol`, `.port`, `.poll_interval_us` | MTCL options (see [Backends](#backends))               |
| `capio.discovery.selected`            | How servers find each other: `mcast` (default) or `fs` (token files on a shared filesystem) |
| `capio.discovery.config.mcast.address`, `.port` | Multicast discovery address and port (default `224.0.0.2`, `22334`)       |
| `capio.discovery.config.fs.token_directory`     | Token directory for `fs` discovery (default `.capio_tokens/`)             |
| `capio.location.query_timeout_ms`     | How long a file lookup waits for the other servers to answer (default 5000)         |
| `capio.location.requery_interval_ms`  | How often a server waiting for a file to be created asks again (default 500)        |
| `capio.cache.lines`, `.line_size`     | Cache lines shared with each application, and their size (`CAPIO_CACHE_LINES`, `CAPIO_CACHE_LINE_SIZE`) |
| `capio.storage.file_initial_size`, `.prefetch_data_size` | `CAPIO_FILE_INIT_SIZE`, `CAPIO_PREFETCH_DATA_SIZE`               |
| `capio.continue_on_error`             | Try to keep running after a fatal error. Only for debugging: behaviour is undefined |

The other `capiocl.*` keys (the multicast and file system monitors, the API address) are passed to CAPIO-CL, see the
template.

### Backends

| Backend   | Description                                                      |
|-----------|------------------------------------------------------------------|
| `none`    | Default. No communication between servers                        |
| `mtcl`    | Communication through MTCL                                       |
| `mpi`     | Communication through MPI (only if built with MPI)               |
| `mpisync` | Like `mpi`, but with blocking receives (only if built with MPI)  |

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

## Environment variables

### Server and application

| Variable                | Description                                                                |
|-------------------------|----------------------------------------------------------------------------|
| `CAPIO_WORKFLOW_NAME`   | Must match the `"name"` field of the configuration file (default `CAPIO`)  |
| `CAPIO_CACHE_LINES`     | Number of cache lines between application and server (default: 10)         |
| `CAPIO_CACHE_LINE_SIZE` | Size of a cache line, in bytes (default: 256KB)                            |
| `CALF_LOG_DIR`          | Directory for log files (default: `./capio_logs`). Needs `CAPIO_LOG`       |
| `CALF_LOG_PREFIX`       | Log file name prefix. Needs `CAPIO_LOG`                                    |

### Server only

| Variable                    | Description                                                                         |
|-----------------------------|-------------------------------------------------------------------------------------|
| `CAPIO_METADATA_DIR`        | Counters of `on_close:N`, shared by the servers (default: the directory of `capio.root`) |
| `CAPIO_FILE_INIT_SIZE`      | Bytes preallocated for each new file (default: 4GB)                                 |
| `CAPIO_PREFETCH_DATA_SIZE`  | If set, data transfers between servers are at least this many bytes                 |
| `CAPIO_MTCL_ADVERTISE_HOST` | Address the other servers use to reach this one with the `mtcl` backend (default: the hostname). See [Backends](#backends) |

### Application only

| Variable         | Description                                                                       |
|------------------|-----------------------------------------------------------------------------------|
| `CAPIO_DIR`      | CAPIO mount point of the application, the `/` of the server                       |
| `CAPIO_APP_NAME` | Must match the `"name"` of the step in the configuration `IO_Graph` (default `default_app`) |

## Upgrading from CAPIO 1.0

CAPIO 2.0 is not a drop-in replacement for 1.0. Check your launch scripts:

- The server is configured with a YAML file and `-o KEY=VALUE` (see [Server options](#server-options)), in place of the
  command line options of 1.0 such as `-c conf.json`.
- `CAPIO_DIR` is only read by the applications. Give `capio.root` to the server if it must keep files on disk.
- MPI is no longer required, and servers do not need to be started with `mpiexec` unless they use the `mpi` or
  `mpisync` backend.
- Configuration files are handled by [CAPIO-CL](https://github.com/High-Performance-IO/CAPIO-CL).
- Logging is provided by CALF: use `CALF_LOG_DIR` and `CALF_LOG_PREFIX`.

## Known limitations

- With several nodes, `rename` and `unlink` only work on files held by the local server
  ([#329](https://github.com/High-Performance-IO/capio/issues/329)).
- Directory entries assume that each file has a single producer
  ([#333](https://github.com/High-Performance-IO/capio/issues/333)).
- `libcapio_posix.so` and `libcapio_posix_fs.so` cannot be used in the same workflow
  ([#337](https://github.com/High-Performance-IO/capio/issues/337)).
- Paths that reach `CAPIO_DIR` through a symbolic link are not recognised as CAPIO paths
  ([#324](https://github.com/High-Performance-IO/capio/issues/324)).
- `chmod` and `chown` of CAPIO files have no effect with `libcapio_posix.so`, and are not supported by
  `libcapio_posix_fs.so` ([#320](https://github.com/High-Performance-IO/capio/issues/320)).
- With `libcapio_posix.so`, a file renamed out of `CAPIO_DIR` is not written to the file system
  ([#343](https://github.com/High-Performance-IO/capio/issues/343)), and close-on-exec descriptors are not closed in
  the server across an `exec` ([#314](https://github.com/High-Performance-IO/capio/issues/314)).

See the [open issues](https://github.com/High-Performance-IO/capio/issues) for the full list.

## Development

### Run the tests

Build with the tests, and install them next to CAPIO:

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Debug -DCAPIO_BUILD_TESTS=ON -DCAPIO_LOG=ON
cmake --build build -j$(nproc)
sudo cmake --install build
sudo ldconfig
```

The unit tests of the client and of the server, and the file system streaming tests, run on their own:

```bash
CAPIO_DIR=/tmp capio_posix_unit_tests
CAPIO_DIR=/tmp capio_server_unit_tests
capio_fs_streaming_tests
```

The system call tests run preloaded, with a server:

```bash
mkdir -p /tmp/capio && cd /tmp/capio
echo '{"name": "CAPIO", "IO_Graph": [], "exclude": ["/aNonExistingFile", "/"]}' > test_config.json
capio_server -o capiocl.config_path=test_config.json &
sleep 5
CAPIO_DIR=/tmp/capio LD_PRELOAD=libcapio_posix.so capio_syscall_unit_tests
kill %1
```

The multinode tests run in containers, see [`capio/tests/integration`](https://github.com/High-Performance-IO/capio/tree/master/capio/tests/integration):

```bash
docker build --build-arg CAPIO_BUILD_TESTS=ON --build-arg CMAKE_BUILD_TYPE=Debug \
  --build-arg ENABLE_COVERAGE=ON --target coverage --tag alphaunito/capio:multinode .
cd capio/tests/integration
docker compose up --abort-on-container-failure
docker compose down -v
```

### Code style

C++ sources are formatted with `clang-format` 23.1.5 and the `.clang-format` file of the repository, and spelling is
checked with [codespell](https://github.com/codespell-project/codespell).

### Documentation

The source code documentation is generated with Doxygen (1.9.8 or newer), using the
[doxygen-awesome-css](https://github.com/jothepro/doxygen-awesome-css) theme:

```bash
cd doxy
git clone --depth 1 --branch v2.5.0 https://github.com/jothepro/doxygen-awesome-css.git theme
doxygen Doxyfile
```

The HTML output is written to `doxy/html`. CI fails on any Doxygen warning.

### Continuous integration and releases

The [CI pipeline](https://github.com/High-Performance-IO/capio/actions/workflows/ci-tests.yaml) runs in stages, and a
failure stops the stages that follow:

1. Unit tests on every supported compiler, tests in the Docker image, and multinode tests
2. Upload of the coverage reports to Codecov
3. `clang-format` and `codespell` checks
4. Doxygen build, tests with sanitizers, and the memory allocator benchmark
5. Release, on pushes to `master` only

A release is made from the version in `CMakeLists.txt`, if there is no tag for it yet. A version with a suffix
(`CAPIO_VERSION_SUFFIX`, such as `-alpha.1`) becomes a GitHub pre-release; a version without it becomes a release, and
its Docker image is pushed.

## Examples

[High-Performance-IO/IO-pattern-benchmarks](https://github.com/High-Performance-IO/IO-pattern-benchmarks) contains
producer, consumer and producer-consumer applications that exercise different file access patterns and workflow
topologies, with a CAPIO-CL configuration and a script to run them on CAPIO.
More documentation is available at [https://capio.hpc4ai.it/docs](https://capio.hpc4ai.it/docs).

## Report bugs and get help

- [Create an issue](https://github.com/High-Performance-IO/capio/issues/new)
- [Official documentation](https://capio.hpc4ai.it/docs)

## CAPIO team

- Marco Edoardo Santimaria – <marcoedoardo.santimaria@unito.it> (Designer & Maintainer)
- Iacopo Colonnelli – <iacopo.colonnelli@unito.it> (Workflow Support & Maintainer)
- Massimo Torquati – <massimo.torquati@unipi.it> (Designer)
- Marco Aldinucci – <marco.aldinucci@unito.it> (Designer)

Former members:

- Alberto Riccardo Martinelli – <albertoriccardo.martinelli@unito.it> (Designer & Maintainer)

## Publications

- [![CAPIO methodology](https://img.shields.io/badge/CAPIO%20Methodology%20(Use%20this%20to%20cite%20CAPIO)-10.1016/j.future.2025.108159-%23cc5500?logo=doi&logoColor=white&labelColor=2b2b2b)](http://dx.doi.org/10.1016/j.future.2025.108159)
- [![CAPIO middleware](https://img.shields.io/badge/HiPC%202023%20Paper-10.1109/HiPC58850.2023.00031-%23cc5500?logo=doi&logoColor=white&labelColor=2b2b2b)](http://dx.doi.org/10.1109/HiPC58850.2023.00031)
- [![CAPIO-CL](https://img.shields.io/badge/CAPIO--CL-10.1007/s10766--025--00789--0-%23cc5500?logo=doi&logoColor=white&labelColor=2b2b2b)](https://doi.org/10.1007/s10766-025-00789-0)
