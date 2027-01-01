# Writing code for CAPIO with an AI agent

These are the choices of the maintainers on how code is written in CAPIO. An agent follows them
when it writes or changes code. The file is a work in progress: it grows as more choices are made.

## Layout and build

- `capio/common` holds what the client and the server share, `capio/posix` the interception library,
  `capio/libcapio` the non-interception client libraries (`libcapio` and `libcapio_fs`),
  `capio/server` the server, and `capio/tests` the unit, integration, FS-streaming and benchmark
  tests.
- The posix component is built in two variants from the same sources: `capio_posix` (the memory
  variant, which streams through the server) and `capio_posix_fs` (the FS variant, which works on the
  files). `capio/libcapio` compiles those same `capio/posix/src/*.cpp` handler classes (replacing
  `src/kernel.cpp` with `capio/libcapio/src/kernel_libc.cpp`, with no `libsyscall_intercept`
  dependency) into `libcapio` and `libcapio_fs` behind `CapioClient` and `CapioServer`
  (`libcapio.hpp`). A change to a handler is checked in both variants.
- CAPIO uses C++17 and builds with `-Wall -pedantic -Werror` in Debug and `-O3 -Werror` in Release.
  CI builds with GCC 12-16 and Clang 14, 17-18, and 20-23 on both x86_64 and aarch64: code cannot
  assume x86-only system calls (`SYS_open`, `SYS_fork`, `SYS_unlink`, ...) or newer kernel headers
  without guards (`CAPIO_HAS_IO_URING`, `CLOSE_RANGE_CLOEXEC`).
- `capio_server`, `capio`, `capio_fs`, `capio_server_unit_tests`, `capio_libcapio_unit_tests`,
  `capio_libcapio_fs_unit_tests` and `capio_memory_allocator_benchmark` also build and run on macOS,
  where `CAPIO_BUILD_POSIX` defaults to `OFF` and `CAPIO_BUILD_LIBCAPIO` defaults to `ON`. macOS CI
  runs in its own workflow (`.github/workflows/macos-tests.yml`), separate from `ci-tests.yaml`, so
  hosted macOS runner scarcity or runner-acquisition failures never fail or stall `CI Tests`.
  The code is written with the calls and the names of Linux. `capio/common/platform.hpp` translates to
  macOS those that it lacks, or that behave in another way there (`shm_open`, `sem_wait`, `mremap`,
  `eventfd`, `gettid`, `off64_t`, ...), and adds nothing on Linux. A file that uses one of them includes
  it. A difference between the systems goes in that file: other code, except the tests of what macOS
  cannot do, has no `#ifdef __APPLE__`. macOS has no unnamed semaphores: the server does not use them.
- On macOS, MTCL does not report that another server has left: a client that waits for it stays
  blocked.
- Configure with `-DCAPIO_BUILD_TESTS=ON`. `-DCAPIO_LOG=ON` turns on logging, in Debug builds only.
  With `-DCAPIO_SANITIZERS=address,undefined`, `capio_enable_sanitizers` instruments `capio_server`,
  `capio`, `capio_fs`, `capio_posix_unit_tests`, `capio_libcapio_unit_tests`,
  `capio_libcapio_fs_unit_tests` and `capio_server_unit_tests` directly, not the preloaded client
  libraries. The syscall and FS-streaming test executables are not themselves instrumented; their
  requests may go through a sanitized server. The [developer guide](https://capio.hpc4ai.it/docs/capio_testing.html) has the
  commands that run the tests.
- `capio/posix` collects its sources with `GLOB ... CONFIGURE_DEPENDS`, whereas `capio/server` and
  several test directories use plain `GLOB` or `GLOB_RECURSE`. Re-run CMake configure after adding a
  source file, and generally after adding a test source.

## Classes

These rules govern new code; they are not a claim that the whole tree already complies. Legacy
exceptions include free helpers in server `utils/common.hpp` and constructor-injected
`HomeNodeService` configuration; legacy names and include guards may also differ.

- Avoid free functions: everything is a member of a class, and the execution is the interaction of
  those classes. A free function is added only when it cannot be a member, and the pull request
  says why, in a comment above it and in its description. Do not add one for convenience.
  The one that exists in `capio/posix` is the load-time constructor of the library, `init()`: it
  stays a free function, not a member of `Interceptor`.
- Global state is component-specific. New posix code uses `inline` global pointers declared after
  their class, including `inline thread_local ClientRequests *client_requests;` for one of each
  thread, `inline FileDescriptorTable *fd_table;` and `process_state` for the process. The server
  instead declares shared globals as `extern` in `utils/server_state.hpp` and defines them in
  `capio_server.cpp` and the server unit-test `main`; `capio_cl_engine` is declared separately where
  needed. Follow the convention of the component, not one tree-wide pattern.
- A class initialises its own state. Its constructor takes only what its owner alone knows, such as
  the thread id; the class reads its configuration itself.
- Server startup objects created by `capio_server.cpp` or the selection functions have a static `void
  make` member. The member keeps constructor arguments and backend or discovery configuration lookups
  next to the class; the selection code only chooses the class and calls `make`. The factory assigns
  the corresponding global declared in `utils/server_state.hpp`. Existing constructors remain
  available for unit tests and dependency injection; singleton accessors and owned dependencies are
  not turned into factories.
- **A class never assigns a global pointer to itself or to its members, except for the startup `make`
  members above.** No `cache = this;` in a
  constructor, no `fd_table = &_fdTable;`, and no destructor that clears the pointer. The code that
  makes the object assigns and clears the pointers explicitly, where it makes it, and points them to
  members through getters:

  ```cpp
  thread_context  = new ThreadContext(tid);
  cache           = &thread_context->getCache();
  client_requests = &thread_context->getRequests();
  ```

  Whoever deletes an object clears the pointers in the same way.
- The name of a class is in CamelCase. That of a class that handles system calls starts with `Capio`
  (`CapioClose`, `CapioDescriptor`); that of a class that holds state need not (`ClientRequests`,
  `FileDescriptorTable`).
- The name of a member, function or attribute, is in camelCase (`closeRange`, `fcntlDupFd`,
  `setflMask`), with no `capio_` prefix: the class already says it. Private attributes (and private
  shared helpers where used, e.g. `CapioOpen::_open`) carry a leading underscore (`_tid`, `_cache`,
  `_fd`).
- The members are declared in this order: private, then protected, then public.
- A class that handles system calls has one public member for each system call, named after it
  (`CapioOpen::open`, `openAt`, `creat`). The steps they share are private, or protected when the
  unit tests call them: the test fixture then derives from the class.
- New classes have no `#if defined(SYS_*)` guards around syscall handlers. The adapter declares its
  members on every architecture; `buildSyscallTable()` guards registration separately. CMake generates
  `CAPIO_SYSCALL_TABLE_SIZE` from the compiler's kernel headers. A guard inside a function body is
  accepted when it chooses code (for instance a `SYS_` constant that some architecture lacks, or a
  `F_*` command that depends on the kernel headers).
- All new code is documented with Doxygen, and so is code that is moved or changed: every class
  says what it is for, and every member (functions, attributes, constants, enumerators) has a
  comment. For a function: what it does, `@param` for each parameter, `@return` and, when it can
  throw, `@throws`. Use `/** ... */` above the member, or `///<` after an attribute. CI fails
  on any warning of Doxygen (a malformed comment, an unresolved reference, a mismatched parameter
  name), with the settings of capio-tools: `manual/build.py check capio <folder of capio>` there runs
  the same check. It is not a blanket missing-comment check: `EXTRACT_ALL=YES`, `WARN_NO_PARAMDOC=NO`,
  and exclusion of `*/tests/*` limit what CI reports.

## Files

- A class has its declarations in a header and its code in a source file. In the posix component the
  header of a class that handles system calls is in `handlers/`, that of any other class in
  `utils/`, and the source file is in `src/`, which CMake collects with a glob. The file is named
  after the class in snake case (`CapioClose` is `capio_close.hpp` and `capio_close.cpp`).
- The POSIX per-thread caches are split by responsibility: `WriteCache` uses
  `utils/write_cache.hpp` and `src/write_cache.cpp`, `ReadCache` uses `utils/read_cache.hpp` and
  `src/read_cache.cpp`, `ConsentCache` uses `utils/consent_cache.hpp` and `src/consent_cache.cpp`,
  and `ReadCacheFS` uses `utils/read_cache_fs.hpp` and `src/read_cache_fs.cpp`. The `Cache` facade
  keeps the handler-facing API and owns all four implementations.
- `FileDescriptorTable` keeps the in-memory descriptor operations and the exec-facing
  `FileDescriptorTable(long)`/`createSnapshot()` facade. `FileDescriptorSnapshot` owns the snapshot
  file format and `/dev/shm` serialization/I/O in `utils/file_descriptor_snapshot.hpp` and
  `src/file_descriptor_snapshot.cpp`.
- New headers use `#ifndef CAPIO_..._HPP` include guards, not `#pragma once`. Legacy nonconforming
  names and include guards are exceptions, not a pattern to copy.
- The adapter, which registers the system calls, is in `syscall/` of the posix component, with the
  build of libsyscall_intercept.
  The header of the `Interceptor` is there too; its hook code is in `libcapio_posix.cpp`, which only
  the library is built from, and its syscall classification helpers (`isThread`, `createsProcess`)
  are in `syscall/interceptor.cpp`, which the library and POSIX unit tests build from (not `src/`).
- Before every push, the changed files are formatted with `clang-format` and the `.clang-format` of
  the repository (`clang-format -i`). CI checks all `.h`, `.c`, `.hpp` and `.cpp` files under `capio`,
  not just changed files, with version 23.1.5. Codespell also runs, so check spelling.
  The CMake targets `format`, `format-check`, `codespell-check`, `codespell-fix` and `pre-push`
  (backed by `scripts/conformance.sh`) run these same formatting and spelling steps locally.
  A function made only of `MEMORY_MODE` and `FS_MODE` needs `// clang-format off` around it, or the
  two lines are mangled.

## Logging and errors

- Every function that uses `LOG` has its own `START_LOG` at the start, and logging is compiled out
  unless `CAPIO_LOG` is on, so a log line costs nothing in a Release build.
- A handler returns a `CPResult_t`: the result of the call, a negated errno when it fails, or
  `CAPIO_TO_KERNEL` when the kernel runs the call (a path that is not CAPIO's, a descriptor that is
  not a file).
- A call that CAPIO does not serve on a CAPIO file in this variant throws
  `CapioUnimplementedException`, and does not return a wrong answer. The `Interceptor` reports an
  exception and ends the process. Reserve `ERR_EXIT` for unrecoverable internal or configuration
  errors (such as a failed `/dev/null` open or an invalid `CAPIO_DIR`).

## Handlers of the posix component

- Two levels: the classes do the work, and the adapter above them extracts the arguments of a
  system call, casts them, calls the class, and builds the syscall table.
- The request codes and the handler tables are written by hand: no X-macros and no preprocessor lists.
- The adapter (`syscall/capio_syscall_adapter.hpp`) only casts the arguments: checks on them, and the
  choice between the variants, are in the class.
- Variant-specific code uses `MEMORY_MODE({ ... })` and `FS_MODE({ ... })` (`capio/common/syscall.hpp`).
  In the memory variant CAPIO backs descriptors with `/dev/null` and streams reads and writes
  through its caches and the server; in the FS variant the kernel opens, reads and writes the real
  files and CAPIO coordinates producers and commits via `*_fs` requests and `CAPIO_FS_*` flags.
- **For new code, no re-entrant libc syscalls inside `capio/posix`.** Never call libc wrappers
  (`open`, `close`, `read`, `stat`, `realpath`, ...) that invoke intercepted system calls: call the
  member of `Kernel` (`utils/kernel.hpp`) of that system call (including `Kernel::gettid()` in
  `capio/common`, which falls back to `syscall(SYS_gettid)` on the server via `common/syscall.hpp`),
  and wrap unavoidable libc helpers such as `realpath` with `syscall_no_intercept_flag`. Legacy
  violations remain debt; do not copy them into new code.
- `Kernel` has one typed static member for each system call that the posix component makes to the
  kernel itself, which returns the result or the negated errno, as `syscall_no_intercept` does.
  `src/kernel.cpp` makes them with `syscall_no_intercept`: no other file of `capio/posix` calls it
  with a `SYS_*` number, and only `src/kernel.cpp`, `libcapio_posix.cpp`, and `syscall/` include
  `<libsyscall_intercept_hook_point.h>`. `Interceptor` configures CALF's syscall handler
  (`SET_CALF_SYSCALL_HANDLER`), not `ThreadContext`. A new system call gets a member in `Kernel`.
  A program that runs the handlers without intercepting system calls (PyCAPIO, on macOS) builds its
  own source file of the class instead and needs nothing of `libsyscall_intercept`, so the members
  say nothing of the system they run on. A guard on a `SYS_*` number that only picks the call
  (`dup2`, `close_range`) is in the member, not at the call site.
- **Fork and clone hooks must not allocate:** glibc holds its malloc lock across `fork()`. A forked
  child defers its `ThreadContext` setup until its first handled system call (`ThreadContext::settle`),
  and a `vfork` or `posix_spawn` child runs in its parent's memory and TLS, so its calls go straight
  to the kernel.
- `FileDescriptorTable` stores `DescriptorObject` instances (`FileObject`, `CapioRing`, ...).
  Handlers that apply only to CAPIO files check `fd_table->isFile(fd)`; descriptor-level operations
  (`close`, `close_range`, `dup`, `fcntl`) work on any entry with `contains(fd)` or `object(fd)`.
  Its methods lock internally, and the lock is non-recursive: do not make a nested table call or a
  CAPIO-handled syscall while holding it. `protectAcrossFork()` resets the table lock across fork;
  before exec, `createSnapshot()` writes the descriptor snapshot to `/dev/shm` for the next program.

## Server

- Headers live in `capio/server/include/` (`client-manager/`, `remote/`, `storage/`, `utils/`, and
  `handlers.hpp`), and sources in `capio/server/src/` (with client request handlers in
  `src/handlers/`). Existing client request handlers in `handlers.hpp` are free functions
  (`*_handler`) from before the class rule: new subsystems follow the class rules above, while edits
  to existing handler files match their surroundings unless refactoring them.
- The client manager keeps live-client and producer tracking in `ClientManager`. `ClientHistory`
  owns the optional bounded history, `CloneGate` owns clone continuation synchronization, and
  `ClientChannels` owns the shared request queue and per-client data and reply queues. The extracted
  classes use explicit dependencies and do not access server global pointers; `ClientManager` keeps
  the public API used by the request handlers. With control disabled, `ClientHistory` returns before
  taking its history lock, constructing or allocating a deque, or reading a timestamp. Their headers
  use short names under `capio/server/include/client-manager/`: `channel.hpp`, `history.hpp`,
  `manager.hpp`, `clone.hpp`, and `request.hpp`.
- `CapioFile` keeps the file buffer, path, and waiter synchronization. `SectorMap` owns the sparse
  `[start, end)` ranges, their merge and seek algorithms, and `_mutex`; its public operations lock
  internally. `CapioFile` delegates compound buffer and directory critical sections to SectorMap's
  callback-based shared or exclusive locking, so those sections keep their lock order without a
  CapioFile-owned `_mutex_sectors` or sector lock guards.
  `FileMetadata` owns and synchronizes the `struct stat`, including its default initialization and
  attribute updates. `CommitTracker` owns the atomic open, close, and directory-entry counts and the
  commit/removal threshold predicates. `CapioFile` retains its public API and delegates to these
  classes; it does not own a waiter registry or a waiter state machine. `CapioFileGuard` is a
  separate class in `storage/file/guard.hpp` and `capio_file_guard.cpp`; it accesses the
  registration through `CapioFile`'s friend declaration.
- `StorageManager` owns the in-memory path registry and delegates descriptor state to `FdTable`;
  `FsStorageManager` owns file-system commit/listing state and delegates its process/descriptor
  paths to `FsFdTable`. The two tables are separate single-map implementations with no shared base.
  They do not access server globals. When a compound operation holds both the descriptor and storage
  locks, it takes the descriptor lock first, as the original managers did. `DTO::FileInfo` and
  `DTO::FileBytes` are immutable inspection DTOs in `storage/dto.hpp`; `StorageManager` keeps
  compatibility aliases. `DirectoryEntryFormatter` owns `linux_dirent64` construction and slicing,
  including real-directory reads through an explicit real path; registry lookup and commit decisions
  stay in the managers. Headers under `capio/server/include/storage/` keep the top-level managers
  and shared types at the root (`manager.hpp`, `fs_manager.hpp`, `dto.hpp`,
  `directory_entry_formatter.hpp`) and group internals into `fd/` (`table.hpp`, `fs_table.hpp`),
  `file/` (`file.hpp`, `guard.hpp`, `remote.hpp`, `commit_tracker.hpp`, `metadata.hpp`,
  `sector_map.hpp`), and `buffer/` (`buffer.hpp`, `heap.hpp`, `mapped.hpp`).
- `ThreadManager` owns the thread/waiter registry and the `Active -> Completed | Released |
  Cancelled` lifecycle. A terminal transition is synchronized and wins exactly once. `RELEASE`
  answers through its registered callback without terminating the thread; completion and release
  therefore cannot both answer. `ThreadManager::stop()` marks active waiters `Cancelled`; their
  owners must wake them, and file teardown notifies and waits for its guards before destroying the
  condition variables.
- Every asynchronous file wait owns a `CapioFileGuard` before its thread can start. Use
  `StorageManager::createFileGuard(path)` to construct the guard while holding `_mutex_storage`
  shared; constructing a guard after `tryGet()` releases that lock races with file removal. The guard
  keeps the `CapioFile` and its synchronization state alive during the wait. It is reset immediately
  after the wait, before a storage lookup or a client/server answer; subsequent file access
  re-resolves the path. A raw `CapioFile &` must not be used after its guard is reset.
  `CapioFileGuard` is movable so a guard can be moved into a non-releasable waiter without a new
  heap allocation. Releasable waits retain their answer arbitration and may use a shared guard.
- Registry snapshots are immutable DTOs. The control JSON fields `releasable` and `released` are
  derived from the lifecycle state and keep their existing names and values. Control-only snapshot
  formatting and allocation happen only when a snapshot is requested; waiter registration adds no
  DTO work when `capio.control.enabled` is false.
- The server never reads the `CAPIO_DIR` environment variable, and file-operation requests always
  carry virtual paths (`/` is `CAPIO_DIR`), never client-side `CAPIO_DIR` prefixes. Only the posix
  component knows `CAPIO_DIR` (`PathResolver::capioDir`), and a path that a client sends is CAPIO's
  by definition. The sole exception is the FS-variant handshake (`handshake_named_handler`), where a
  client sends its `CAPIO_DIR` so the server can set or verify `fs_root()` (its real directory behind
  `/`, otherwise set via `capio.root` / `-r`) and translate virtual paths on disk with
  `fs_root().real(path)`. If the server needs more context for a request (a rename that crosses the
  boundary of `CAPIO_DIR`, for instance), it goes in the arguments of that request, not in a new
  request.
- Client-to-server request codes are declared in `capio/common/requests.hpp` (`CAPIO_REQUEST_*`,
  updating `CAPIO_NR_REQUESTS`) and registered by hand in `ClientRequestManager`
  (`capio/server/src/client_request_manager.cpp`). Server-to-server requests
  (`CAPIO_SERVER_REQUEST_*`, `CAPIO_SERVER_NR_REQUEST`) follow the same pattern.
- Client requests are fixed-size (`CAPIO_REQ_MAX_SIZE`, normally 256 bytes). Path-bearing requests
  put the path last so spaces are preserved, and handlers use `%n` to find its start. Long paths use
  `CAPIO_REQUEST_PATH_PART` chunks, reassembled server-side; FS paths are normalized.
- Client request handling is serialized, and an invalid code is fatal. Remote handlers use a separate
  table, and invalid codes are ignored. Blocking home lookups must not run on the remote listener
  thread.
- A request to another server that blocks a client goes through `RemoteReplies`: `expect()` before it
  is sent, `arrived()` when the reply comes. An error is sent in the `ReplyFormat` that the client
  reads, or the client stays blocked. A client whose server is lost gets `CAPIO_REPLY_SERVER_LOST`,
  and its call fails with `EIO`.
- A new backend implements `isConnected()` and `interrupt()`, and calls `RemoteReplies::serverLost()`
  when it loses a server. MPI cannot detect a loss nor be interrupted.
- The server ignores `SIGPIPE`, and must not end on it: another server can close a connection at any
  time, and libraries such as MTCL write to it from their own threads. The write fails with `EPIPE`.
- On termination, `RemoteListener::stop()` runs before the managers and the backend are freed.
- The servers and the client libraries of a workflow come from the same build: the requests and the
  replies carry no version.
- Remote requests are textual, NUL-terminated and path-last. `send_file`/`recv_file` require
  non-interleavable request/payload framing and payload association with the current request; file
  transfers respect `max_file_transfer_size()`. `WireFrame` (`remote/wire_frame.hpp`) owns the
  shared 17-byte server-frame header, big-endian sizes and payload offsets. The MTCL and tailnet
  backends retain protocol-specific validation, peer/monitor routing and transport I/O; the
  control service's separate 4-byte length-prefixed monitor protocol is not a `WireFrame`.
- Server configuration options are declared by `RuntimeConfigurationSchema`
  (`capio/server/include/utils/runtime_configuration` and
  `capio/server/src/runtime_configuration_schema.cpp`), with their help strings in
  `capio/common/constants.hpp` so `capio_server --genconf` stays in sync. The schema is the single
  source for defaults, option metadata and generated help/docs. `RuntimeConfigurationLoader` owns
  value loading from built-in defaults, the environment, YAML and CLI overrides, in that precedence
  order. YAML scalar values may contain `${ENV_VAR}` references, expanded in one pass before type
  parsing; `$${...}` escapes a literal reference. CLI overrides and values from `option.environment`
  are not expanded, and unset or malformed references are configuration errors.
  `RuntimeConfigurationValidator` owns assignment validation, root validation and secret masking;
  `RuntimeConfigurationRenderer` owns YAML templates and resolved-value output. Their
  headers use short names under `capio/server/include/utils/runtime_configuration`: `config.hpp`,
  `loader.hpp`, `renderer.hpp`, `schema.hpp`, and `validator.hpp`. `RuntimeConfiguration` keeps the
  resolved values, typed getters, CAPIO-CL engine creation and command-line startup. Unknown
  `capio.*` keys are rejected, while unknown `capiocl.*` keys are forwarded.
  `CAPIO_MTCL_ADVERTISE_HOST` is a direct environment-variable exception.
- `ControlSerializer` formats control-protocol JSON, but obtains masked configuration values from
  `RuntimeConfigurationValidator`; it does not own the secret policy. The extracted configuration
  classes receive their schema and validator as explicit dependencies and do not access server
  global pointers.
- MPI is optional (`CAPIO_HAS_MPI`): server changes must still compile when MPI is not installed.
- The tailnet backend is optional too: `CAPIO_ENABLE_TAILNET` (off by default) builds the backend and
  the `headscale` discovery, and `CAPIO_TAILNET_LIBTAILSCALE` the transport, which needs libtailscale
  or Go to build it. The unit tests use a fake transport. `TailnetNode`, `TailnetIdentity` and
  `tailnet_status` use no global of the server, so that capio-tools can compile them.
- The `headscale` discovery works only with the tailnet backend, and is selected explicitly
  (`capio.discovery.selected: headscale`). It reads the list of machines from the tailnet node of the
  server, with no API key. The servers compare their workflow when they connect, so tags are only an
  optional filter.
- Of two tailnet servers, only the one with the smaller name connects. The other makes at most one
  short connection, to open the tunnel (`TailnetBackend::must_knock`).
- Each tailnet server keeps its identity in its own directory under `state_dir`, which may be on a file
  system that the servers share: two servers never use the same identity.
- The control service (`capio/server/include/control/`) is off by default (`capio.control.enabled`), and a
  server that does not enable it does no extra work for it. Connection lifecycle and authentication stay
  in `ControlService`; dispatching, queries, commands, and serialization are separate classes
  (`ControlDispatcher`, `ControlQueries`, `ControlCommands`, and `ControlSerializer`), with `ControlRelay`
  for other servers. These are not client requests. Their headers use short names under
  `capio/server/include/control/`: `commands.hpp`, `dispatcher.hpp`, `queries.hpp`, `serializer.hpp`,
  `relay.hpp`, and `service.hpp`.
- A server relays the control requests for another one over the backend (`ControlRelay`). Only the thread of
  the monitor waits for the reply: the remote listener never does. The server that gets the request does
  not ask for the token, as it trusts the other servers.
- A monitor reaches the control service only over the backend: in the tailnet
  (`capio.control.tailnet_port`), or over MTCL, where `MTCLBackend` keeps the monitors apart from the
  servers and hands them to `ControlService::connect()`. There is no other socket. `CONFIG` hides the
  options whose name is that of a secret (`RuntimeConfigurationValidator::isSecret`).
- The threads of the control service read the state of the server while the request thread changes it: a getter
  that they call copies under a lock (`ClientManager::clients()`, `StorageManager::files()`), and never waits
  for a transfer.
- A waiter that `RELEASE` can answer is started with `ThreadManager::startReleasable`: what it does before its
  answer changes nothing that the client sees, so that a released client gets one answer.

## Comments and Doxygen

- A comment is short and factual: what the code does or why, not what it might do. No long
  speculative explanations.
- A comment is made of plain, grammatical sentences that a reader who does not know the change can
  follow. The comment of an enumerator says what the value is for, and not only what it holds.
- Every non-test header and source file starts with a `/** @file <name> @brief ... */` block
  explaining its role in its component. When two headers share a basename (such as
  `remote/backend/include.hpp`, `remote/discovery/include.hpp`, `remote/handlers.hpp`,
  `remote/handlers/control.hpp`, and `remote/requests.hpp`), use a disambiguating relative path in
  `@file` so Doxygen does not emit duplicate-file warnings.
- Put API documentation (class overview, member descriptions, `@param`, `@return`, `@throws`,
  `@pre`) on the declaration in the header, not duplicated on the out-of-line definition in the
  `.cpp` file (Doxygen concatenates both blocks). In `.cpp` files, document the `@file` header and
  file-local (`static` or anonymous-namespace) helpers and types. Use plain `//` or `/* ... */`,
  never `/** ... */`, for inline notes inside function bodies.
- Write Doxygen comments so a reader can understand how the component fits into CAPIO, not just
  repeat the signature: state ownership, locking order and thread-safety assumptions (for example
  `FdTable` before `_mutex_storage`, or `RemoteListener` vs `ThreadManager` threads), `MEMORY_MODE`
  vs `FS_MODE` differences, `CPResult_t` conventions (result, negated errno, or `CAPIO_TO_KERNEL`),
  and exact wire formats and reply contracts for client and server request handlers.
- Keep Doxygen markup strict and warning-free:
  - Every `@param` name matches the declaration parameter name exactly and has a non-empty
    description; never leave empty `@param` tags or placeholder `@return auto`.
  - Wrap angle-bracket placeholders (such as `` `<path>` `` or `` `<code> <target> <args>` ``) in
    backticks so Doxygen does not parse them as HTML tags.
  - Refer to conditionally compiled symbols (`CAPIO_HAS_MPI`, `CAPIO_ENABLE_TAILNET`,
    `CAPIO_TAILNET_LIBTAILSCALE`) in backticks rather than `@ref`/`@see`, so builds without those
    flags produce no unresolved-reference warnings.
  - Prefer `/// @brief` above a declaration over a long trailing `///<` comment that pushes the
    declaration past 100 columns and causes `clang-format` to wrap the code line (which also makes
    `scripts/code_changed.sh` treat a comment-only edit as a code change).
- Before pushing documentation or comment changes, run `manual/build.py check capio <capio-dir>`
  from `capio-tools`, run `scripts/conformance.sh pre-push` (`clang-format` and `codespell`), and
  for comment-only PRs verify that `scripts/code_changed.sh master HEAD` prints `false`.

## Tests

- The test suite has seven parts:
  - `capio/tests/unit/posix` (`capio_posix_unit_tests`): calls client code directly, memory variant
    only.
  - `capio/tests/unit/libcapio` (`capio_libcapio_unit_tests`, `capio_libcapio_fs_unit_tests`):
    exercises `CapioClient` linked directly against `libcapio` and `libcapio_fs` (no `LD_PRELOAD`)
    against a local `capio_server`.
  - `capio/tests/unit/server` (`capio_server_unit_tests`): tests server components directly.
  - `capio/tests/unit/syscall` (`capio_syscall_unit_tests`): makes real system calls preloaded under
    both `libcapio_posix.so` and `libcapio_posix_fs.so` (`memory_variant()` in `src/helpers.hpp`
    tells which one). They need a running server and are invoked manually for both variants; CTest
    registration covers only the memory preload. CI skips memory-only tests in the FS run via
    `--gtest_filter` (see `.github/workflows/ci-tests.yaml`).
  - `capio/tests/fs_streaming` (`capio_fs_streaming_tests`): end-to-end FS streaming tests.
  - `capio/tests/integration`: multinode tests with MTCL in Docker Compose.
  - `capio/tests/benchmark` (`capio_memory_allocator_benchmark`): a standalone allocator benchmark
    that forces `CAPIO_MEMORY_CHECKS_NONE` for deterministic results.
- In a syscall test, a path under `CAPIO_DIR` that does not exist makes CAPIO wait for a producer to
  create it, and the test hangs until CI times out. A test of a missing file uses a path that the
  configuration of the tests excludes (`aNonExistingFile`), or one outside `CAPIO_DIR`.
- After an unclean server exit (or a coverage build, which skips server teardown), clean up stale
  shared memory with `rm -f /dev/shm/CAPIO* /dev/shm/sem.CAPIO*` before starting another server for
  the same workflow, or the canary stops it from starting.
- When running tests locally with `-DCAPIO_SANITIZERS=address,undefined`, set
  `ASAN_OPTIONS=detect_leaks=0` (per-thread client caches live until process exit),
  `UBSAN_OPTIONS=print_stacktrace=1`, and `OMPI_MCA_memory=^patcher` (Open MPI's memory hooks conflict
  with ASan). CI writes reports to `sanitizers/report.<pid>` and fails if any report file exists,
  including reports from background servers whose exit status is not checked.

## Refactors, documentation and user-facing changes

- A refactor changes no behaviour: the same requests to the server and the same results. The pull
  request says so, or lists the differences.
- The documentation is in [capio-tools](https://github.com/High-Performance-IO/capio-tools), not here:
  `manual/capio/user` is the user guide (concepts and usage), and `manual/capio/developer` the
  developer guide (internals). This repository keeps the comments of the code, a short README and this
  file. Do not add other pages here.
- A change of behaviour, of an option, of an environment variable, of a known limitation, or of the
  subsystem architecture (moving, splitting, or renaming classes or configuration files) comes with
  a pull request to capio-tools that updates `manual/capio/user` and `manual/capio/developer` (and
  `native/CMakeLists.txt` when server configuration or tailnet source files change). The description
  of the CAPIO pull request links it (`High-Performance-IO/capio-tools#N`), and it is merged after
  the CAPIO one. CI gives a notice, never a failure, when the code changes without the link; the
  label `no-docs` removes it.
- Keep user-space docs (`manual/capio/user`) and developer docs (`manual/capio/developer`) aligned
  with the actual code: remove fixed limitations, deleted options or environment variables, and
  stale file paths in the same update, and use exact C++ class names in `architecture.md` and
  `reference.md` so Doxygen links them to the source reference. Verify manual updates locally with
  `CAPIO_SOURCE_DIR=<capio-dir> python3 <capio-tools>/manual/build.py master` so the generated
  options page, cross-links, and Doxygen output build with zero warnings.
- The page of the server options is generated from `RuntimeConfigurationSchema` through
  `RuntimeConfigurationRenderer`: a new option needs no page, but its help string is what users read.
- After a release, a pull request to capio-tools sets the new version in `manual/components.toml`.

## Pull request descriptions

- The title is one line with no final period. A change inside one component starts with it
  (`posix: ...`, `server: ...`). The number is added when the pull request is merged.
- The first line holds the issue links, `Closes #N. Part of #M.`, when there are any. Then comes a
  paragraph on what changes and why. If the pull request continues another, it says so.
- The text is prose: short, plain sentences that a maintainer reads in a minute. No tables, no
  emoji, no list that repeats the diff. A rename is told in a sentence or a short list
  (`capio_tid` is now `ThreadContext::currentTid`).
- A small pull request is one paragraph. A larger one may have `##` headings that fit it (Problem,
  Change, How it works, Measurements). There is no `Tests` section: the checks of the pull request
  show what CI runs. The description says only what CI cannot show, such as a test that was run
  locally because the change is significant.
- It says whether the behaviour changes. If it does, it lists the differences.
- A claim of speed has its measurement: the commit, the machine, the number of runs, and the median
  with the range.
  The versions are run alternately, and the base is measured twice, so that the noise is known.
- It says what is not done and left for a follow-up.
- It is edited when the pull request changes, so it never describes an older version.

## Pull requests and commits

- **Every pull request keeps this file up to date.** When a change makes something written here false
  or incomplete (a file that moves, a class that is renamed, a rule that changes), the same pull
  request edits `AGENTS.md`. A choice of the maintainers that is not written here is added here.
- One class, or one subject, for each pull request. A big one is split before it is opened.
- A fix that concerns every backend, found while working on one of them, goes in its own pull request
  from `master`.
- A follow-up to the work of an open pull request goes in that pull request. An agent asks before it
  opens another one. If a diff grows very large, the agent proposes a split instead of making it.
- An agent never: commits scratch files (handoff notes, `local-test/`, logs, build directories),
  commits secrets, force-pushes or rewrites a branch that others use, merges a pull request, or skips
  CI or the hooks.
- An agent commits and pushes to the branch of the pull request after each change, without asking.
  It may not be able to sign the commits (GPG needs a terminal): it asks once before it pushes unsigned
  commits on a branch.
- Commit messages use a short one-line summary (with a component prefix such as `posix:`, `server:`
  or `docs:` when applicable) and have no `Co-Authored-By` line and no "Generated with" footer.
- For a small change, across commits and pull requests, an agent does not run the test suites on the
  machine of the user: it pushes and watches the GitHub checks. It builds both variants
  (`capio_posix`, `capio_posix_fs`) and the unit-test binaries, to check that they compile. For a
  significant change (a new class, a moved subsystem, a change of behaviour) it also runs the tests
  locally before it pushes.
- CI runs only for the pull requests whose base is `master`, and a push cancels the run in progress on
  the same branch: related commits are pushed together. An agent does not restart a run that a
  maintainer cancelled.
- CI checks `scripts/code_changed.sh` first: a pull request that only touches documentation,
  comments or workflows skips the build and test jobs and runs only format, codespell and the check of
  the Doxygen comments.
  A missing base commit forces `code=true`; added/deleted C/C++ files count as code even if
  comment-only; `scripts/code_changed.sh` itself is not covered by its `capio/*` pattern.
- A change adds tests for the lines it touches, so that the Codecov report of the pull request does
  not show uncovered lines. Moved code counts as touched. A patch coverage under 90% is manually
  inspected, and tests are added where they can be. Codecov project and patch status checks are
  disabled, so the 90% statement is guidance, not a configured gate.
