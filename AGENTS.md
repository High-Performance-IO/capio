# Writing code for CAPIO with an AI agent

These are the choices of the maintainers on how code is written in CAPIO. An agent follows them
when it writes or changes code. The file is a work in progress: it grows as more choices are made.

## Layout and build

- `capio/common` holds what the client and the server share, `capio/posix` the interception library,
  `capio/server` the server, and `capio/tests` the unit, integration, FS-streaming and benchmark
  tests.
- The posix component is built in two variants from the same sources: `capio_posix` (the memory
  variant, which streams through the server) and `capio_posix_fs` (the FS variant, which works on the
  files). A change to a handler is checked in both.
- CAPIO uses C++17 and builds with `-Wall -pedantic -Werror` in Debug and `-O3 -Werror` in Release.
  CI builds with GCC 12-16 and Clang 13-23 on both x86_64 and aarch64: code cannot assume x86-only
  system calls (`SYS_open`, `SYS_fork`, `SYS_unlink`, ...) or newer kernel headers without guards
  (`CAPIO_HAS_IO_URING`, `CLOSE_RANGE_CLOEXEC`).
- Configure with `-DCAPIO_BUILD_TESTS=ON`. `-DCAPIO_LOG=ON` turns on logging, in Debug builds only.
  `-DCAPIO_SANITIZERS=address,undefined` enables sanitizers on the server and the unit tests (not on
  the preloaded client libraries). `docs/development.md` has the commands that run the tests.
- `capio/posix` collects its sources with `GLOB ... CONFIGURE_DEPENDS`, whereas `capio/server` uses
  plain `GLOB_RECURSE`: re-run CMake configure after adding a `.cpp` file to `capio/server`.

## Classes

- Avoid free functions: everything is a member of a class, and the execution is the interaction of
  those classes. A free function is added only when it cannot be a member, and the pull request
  says why, in a comment above it and in its description. Do not add one for convenience.
  The one that exists in `capio/posix` is the load-time constructor of the library, `init()`: it
  stays a free function, not a member of `Interceptor`.
- An object that several classes use is reached through a global pointer, declared after its class in
  the header: `inline thread_local ClientRequests *client_requests;` for one of each thread,
  `inline FileDescriptorTable *fd_table;` for one of the process. It is not a static member of the
  class. There is no other global state.
- A class initialises its own state. Its constructor takes only what its owner alone knows, such as
  the thread id; the class reads its configuration itself.
- **A class never assigns a global pointer to itself or to its members.** No `cache = this;` in a
  constructor, no `fd_table = &_fdTable;`, and no destructor that clears the pointer. This has no
  exception.
- The assignment is explicit, written by the code that makes the object, where it makes it. It also
  points the pointers to the members of the object, which the object gives with a getter:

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
- A class has no `#if defined(SYS_*)` guards. Whatever registers the system calls (the adapter) only
  registers those that can be used. A guard inside a function body is accepted when it chooses code
  (for instance a `SYS_` constant that some architecture lacks, or a `F_*` command that depends on the
  kernel headers).
- All new code is documented with Doxygen, and so is code that is moved or changed: every class
  says what it is for, and every member (functions, attributes, constants, enumerators) has a
  comment. For a function: what it does, `@param` for each parameter, `@return` and, when it can
  throw, `@throws`. Use `/** ... */` above the member, or `///<` after an attribute. CI builds the
  documentation with `WARN_AS_ERROR=FAIL_ON_WARNINGS`, so any warning (a malformed comment, an
  unresolved reference, a mismatched parameter name) fails the build.

## Files

- A class has its declarations in a header and its code in a source file. In the posix component the
  header of a class that handles system calls is in `handlers/`, that of any other class in
  `utils/`, and the source file is in `src/`, which CMake collects with a glob. The file is named
  after the class in snake case (`CapioClose` is `capio_close.hpp` and `capio_close.cpp`).
- Headers use `#ifndef CAPIO_..._HPP` include guards, not `#pragma once`.
- The adapter, which registers the system calls, is in `syscall/` of the posix component, with the
  build of libsyscall_intercept.
  The header of the `Interceptor` is there too; its code is in `libcapio_posix.cpp`, which only
  the library is built from.
- A global that several source files include is `inline`.
- Before every push, the changed files are formatted with `clang-format` (CI checks with version
  23.1.5) and the `.clang-format` of the repository (`clang-format -i`); CI fails otherwise.
  Codespell also runs, so check spelling.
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
- **No re-entrant libc syscalls inside `capio/posix`.** Never call libc wrappers (`open`, `close`,
  `read`, `stat`, `realpath`, ...) that invoke intercepted system calls: call
  `syscall_no_intercept(SYS_...)` directly (or `capio_syscall` in `capio/common`), and wrap
  unavoidable libc helpers such as `realpath` with `syscall_no_intercept_flag`.
- **Fork and clone hooks must not allocate:** glibc holds its malloc lock across `fork()`. A forked
  child defers its `ThreadContext` setup until its first handled system call (`ThreadContext::settle`),
  and a `vfork` or `posix_spawn` child runs in its parent's memory and TLS, so its calls go straight
  to the kernel.
- `FileDescriptorTable` stores `DescriptorObject` instances (`FileObject`, `CapioRing`, ...).
  Handlers that apply only to CAPIO files check `fd_table->isFile(fd)`; descriptor-level operations
  (`close`, `close_range`, `dup`, `fcntl`) work on any entry with `contains(fd)` or `object(fd)`.

## Server

- Headers live in `capio/server/include/` (`client-manager/`, `remote/`, `storage/`, `utils/`, and
  `handlers.hpp`), and sources in `capio/server/src/` (with client request handlers in
  `src/handlers/`). Existing client request handlers in `handlers.hpp` are free functions
  (`*_handler`) from before the class rule: new subsystems follow the class rules above, while edits
  to existing handler files match their surroundings unless refactoring them.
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
- Server configuration options live in `RuntimeConfiguration`
  (`capio/server/src/runtime_configuration.cpp`), with their help strings in
  `capio/common/constants.hpp` so `capio_server --genconf` stays in sync. Precedence from weakest to
  strongest: built-in default, `CAPIO_*` environment variable, YAML file, `-o key=value`.
- MPI is optional (`CAPIO_HAS_MPI`): server changes must still compile when MPI is not installed.

## Comments

- A comment is short and factual: what the code does or why, not what it might do. No long
  speculative explanations.

## Tests

- The test suite has five parts:
  - `capio/tests/unit/posix` (`capio_posix_unit_tests`): calls client code directly, memory variant
    only.
  - `capio/tests/unit/server` (`capio_server_unit_tests`): tests server components directly.
  - `capio/tests/unit/syscall` (`capio_syscall_unit_tests`): makes real system calls preloaded under
    both `libcapio_posix.so` and `libcapio_posix_fs.so` (`memory_variant()` in `src/helpers.hpp`
    tells which one). CI skips memory-only tests in the FS run via `--gtest_filter` (see
    `.github/workflows/ci-tests.yaml`).
  - `capio/tests/fs_streaming` (`capio_fs_streaming_tests`): end-to-end FS streaming tests.
  - `capio/tests/integration`: multinode tests with MTCL in Docker Compose.
- In a syscall test, a path under `CAPIO_DIR` that does not exist makes CAPIO wait for a producer to
  create it, and the test hangs until CI times out. A test of a missing file uses a path that the
  configuration of the tests excludes (`aNonExistingFile`), or one outside `CAPIO_DIR`.
- After an unclean server exit (or a coverage build, which skips server teardown), clean up stale
  shared memory with `rm -f /dev/shm/CAPIO* /dev/shm/sem.CAPIO*` before starting another server for
  the same workflow, or the canary stops it from starting.
- When running tests locally with `-DCAPIO_SANITIZERS=address,undefined`, set
  `ASAN_OPTIONS=detect_leaks=0` (per-thread client caches live until process exit) and
  `OMPI_MCA_memory=^patcher` (Open MPI's memory hooks conflict with ASan).

## Refactors, documentation and user-facing changes

- A refactor changes no behaviour: the same requests to the server and the same results. The pull
  request says so, or lists the differences.
- A change of behaviour, of an option or of the configuration also updates `docs/` and the README,
  in the same pull request.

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
- It says what is not done and left for a follow-up.
- It is edited when the pull request changes, so it never describes an older version.

## Pull requests and commits

- **Every pull request keeps this file up to date.** When a change makes something written here false
  or incomplete (a file that moves, a class that is renamed, a rule that changes), the same pull
  request edits `AGENTS.md`. A choice of the maintainers that is not written here is added here.
- One class, or one subject, for each pull request. A big one is split before it is opened.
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
- CI checks `scripts/code_changed.sh` first: a pull request that only touches documentation,
  comments or workflows skips the build and test jobs and runs only format, codespell and Doxygen.
- A change adds tests for the lines it touches, so that the Codecov report of the pull request does
  not show uncovered lines. Moved code counts as touched. A patch coverage under 90% is inspected,
  and tests are added where they can be.
