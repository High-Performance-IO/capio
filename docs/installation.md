# Installation

## Spack

CAPIO is available through the High Performance IO Spack repository. See
[High-Performance-IO/hpio-spack](https://github.com/High-Performance-IO/hpio-spack) for instructions.

## Docker

Each release (but not pre-releases) is published as [`alphaunito/capio`](https://hub.docker.com/r/alphaunito/capio),
tagged with its version and `latest`, for x86_64 and ARM64. The image has the server and the libraries
installed in `/usr/local`, and starts an SSH server by default. To build it from a checkout:

```bash
docker build -t capio .
```

## Build from source

### Requirements

- Linux, with the GNU C library
- `cmake >= 3.15`, `git`, `pkg-config` and a build tool such as `make` or `ninja`
- A `C++17` (or newer) compiler. CI tests GCC 12–16 and Clang 13–23, on x86_64 and ARM64
- `pthreads`
- Optionally, MPI. When CMake finds it, CAPIO builds the `mpi` and `mpisync` server backends. Otherwise CAPIO builds
  without MPI support, and the `mtcl` backend remains available

### Dependencies

The following dependencies are fetched and built by CMake, so the first configuration needs network access:

- [CAPIO-CL](https://github.com/High-Performance-IO/CAPIO-CL): parsing configuration files and enforcing streaming
  rules.
- [CALF](https://github.com/High-Performance-IO/calf): logging and command line output.
- [alpha-unito/syscall_intercept](https://github.com/alpha-unito/syscall_intercept): intercepting system calls (a fork
  of `pmem/syscall_intercept` with aarch64 support).
- [ParaGroup/MTCL](https://github.com/ParaGroup/MTCL): multi-protocol communication between servers.
- [yaml-cpp](https://github.com/jbeder/yaml-cpp): reading the server configuration file.
- [GoogleTest](https://github.com/google/googletest): tests only.

A dependency that is already installed where CMake looks for it (for example through Spack, or with
`-DCMAKE_PREFIX_PATH=<prefix>`) is used instead of being fetched. CMake prints a `Using pre-installed ...` line for
each one.

### Compile and install

```bash
git clone https://github.com/High-Performance-IO/capio.git capio && cd capio
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
sudo cmake --install build
sudo ldconfig
```

To install without root, add `--prefix <dir>` to the install command, then add `<dir>/bin` to `PATH` and the library
directory (`<dir>/lib` or `<dir>/lib64`) to `LD_LIBRARY_PATH`.

### CMake options

- `-DCAPIO_LOG=TRUE` (default `FALSE`): Enable logging. Only takes effect in `Debug` builds.
- `-DCAPIO_BUILD_TESTS=TRUE` (default `FALSE`): Build the test suite.
- `-DCAPIO_BUILD_SERVER=FALSE` (default `TRUE`): Skip building `capio_server`.
- `-DCAPIO_BUILD_POSIX=FALSE` (default `TRUE`): Skip building the interception libraries.
- `-DCAPIO_MEMORY_CHECKS=<full|fast|none>` (default `full`): How the server checks node memory before allocating
  buffers.
- `-DCAPIO_SANITIZERS=address,undefined` (default empty): Build the server and the unit tests with these sanitizers.
- `-DENABLE_COVERAGE=TRUE` (default `FALSE`): Collect code coverage. Only takes effect in `Debug` builds.

> [!WARNING]
> Use the logger only to debug short runs. It slows the workflow down heavily and writes huge log files, which can fill
> up the file system. The logs record file names and the arguments of system calls: check them for sensitive
> information before sharing them.

If a requested file buffer is larger than the memory reported by `CAPIO_MEMORY_CHECKS`, the allocation is capped to
that memory, and a warning is printed when it is less than 10% of the requested size:

- `full`: reads `MemAvailable` from `/proc/meminfo` (free memory plus reclaimable cache). This is the only way to know
  the memory that is actually allocatable.
- `fast`: reads only the free memory with `sysconf`, without file I/O. It ignores reclaimable cache, so allocations
  may be capped more than needed.
- `none`: disables the check.
