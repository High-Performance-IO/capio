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
- Configure with `-DCAPIO_BUILD_TESTS=ON`. `-DCAPIO_LOG=ON` turns on logging, in Debug builds only.
  `docs/development.md` has the commands that run the tests.

## Classes

- Avoid free functions: everything is a member of a class, and the execution is the interaction of
  those classes. A free function is added only when it cannot be a member, and the pull request
  says why, in a comment above it and in its description. Do not add one for convenience.
  The one that exists is the load-time constructor of the posix library, `init()`: it stays a free
  function, not a member of `Interceptor`.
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
  `setflMask`). It has no `capio_` prefix: the class already says it.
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
  documentation, so a malformed comment fails the build.

## Files

- A class has its declarations in a header and its code in a source file. In the posix component the
  header of a class that handles system calls is in `handlers/`, that of any other class in
  `utils/`, and the source file is in `src/`, which CMake collects with a glob. The file is named
  after the class in snake case (`CapioClose` is `capio_close.hpp` and `capio_close.cpp`).
- The adapter, which registers the system calls, is in `syscall/` of the posix component, with the
  build of libsyscall_intercept.
  The header of the `Interceptor` is there too; its code is in `libcapio_posix.cpp`, which only
  the library is built from.
- A global that several source files include is `inline`.
- Before every push, the changed files are formatted with clang-format, with the `.clang-format` of
  the repository (`clang-format -i`); CI fails otherwise. Codespell also runs, so check spelling.
  A function made only of `MEMORY_MODE` and `FS_MODE` needs `// clang-format off` around it, or the
  two lines are mangled.

## Logging and errors

- A function that logs starts with `START_LOG`, and logging is compiled out unless `CAPIO_LOG` is on,
  so a log line costs nothing in a Release build.
- A handler returns the result of the call, a negated errno when it fails, or `CAPIO_TO_KERNEL` when
  the kernel runs the call (a path that is not CAPIO's, a descriptor that is not a file).
- A call that CAPIO does not serve on a CAPIO file throws `CapioUnimplementedException`, and does not
  return a wrong answer. The `Interceptor` reports an exception and ends the process.

## Handlers of the posix component

- Two levels: the classes do the work, and the adapter above them extracts the arguments of a
  system call, casts them, calls the class, and builds the syscall table.
- The request codes and the handler tables are written by hand: no X-macros and no preprocessor lists.
- The adapter (`syscall/capio_syscall_adapter.hpp`) only casts the arguments: checks on them, and the
  choice between the variants, are in the class.
- A function that uses `LOG` has its own `START_LOG`.

## Server

- The server never knows `CAPIO_DIR`: it does not read, receive or store it, in any form. Only the
  posix component knows it (`PathResolver::capioDir`), and a path that the client sends is CAPIO's by
  definition. If the server needs more context for a request (a rename that crosses the boundary of
  `CAPIO_DIR`, for instance), it goes in the arguments of that request, not in a new request.

## Comments

- A comment is short and factual: what the code does or why, not what it might do. No long
  speculative explanations.

## Tests

- `tests/unit/posix` calls the code directly and is built for the memory variant only.
  `tests/unit/syscall` makes real system calls and runs under both variants: `memory_variant()`
  in `helpers.hpp` tells which one.
- In a syscall test, a path under `CAPIO_DIR` that does not exist makes CAPIO wait for a producer to
  create it, and the test hangs until CI times out. A test of a missing file uses a path that the
  configuration of the tests excludes (`aNonExistingFile`), or one outside `CAPIO_DIR`.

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
- Commit messages and pull request descriptions have no `Co-Authored-By` line and no "Generated with"
  footer.
- For a small change, across commits and pull requests, an agent does not run the test suites on the
  machine of the user: it pushes and watches the GitHub checks. It builds both variants
  (`capio_posix`, `capio_posix_fs`) and the unit-test binaries, to check that they compile. For a
  significant change (a new class, a moved subsystem, a change of behaviour) it also runs the tests
  locally before it pushes.
- A change adds tests for the lines it touches, so that the Codecov report of the pull request does
  not show uncovered lines. Moved code counts as touched. A patch coverage under 90% is inspected,
  and tests are added where they can be.
