# Using CAPIO

## How it works

A CAPIO deployment has three parts:

- **`capio_server`**, one per node. It tracks the files of the workflow, and talks to the servers of the other nodes.
- **An interception library**, preloaded into each application with `LD_PRELOAD`. It catches the system calls on the
  files below the directory named by `CAPIO_DIR`, and leaves every other call to the kernel.
- **A [CAPIO-CL](https://github.com/High-Performance-IO/CAPIO-CL) configuration file**, which says which step produces
  and consumes each file, and when the data of a file can be consumed.

There are two interception libraries, for two ways of streaming:

- `libcapio_posix.so` keeps the files of `CAPIO_DIR` in the memory of the servers: `CAPIO_DIR` does not even have to
  exist. CAPIO moves the data.
- `libcapio_posix_fs.so` leaves them on the file system: `CAPIO_DIR` exists, on a file system that the nodes share.
  CAPIO only coordinates who waits for what.

A workflow uses one of the two, see [Streaming through the file system](#streaming-through-the-file-system).

You don't need to modify your application code. Just follow these steps.

## 1. Write a configuration file

Write a CAPIO-CL configuration file to inject streaming into your workflow. Refer to the
[CAPIO-CL repository](https://github.com/High-Performance-IO/CAPIO-CL) and the
[CAPIO-CL docs](https://capio.hpc4ai.it/capiocl/) for details. A minimal example, `conf.json`:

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

A directory (`dirname`) with the rule `on_n_files` is complete when it has `n_files` entries, whatever the rule of its
files. With `libcapio_posix.so`, one with `on_close` or `on_termination` is complete when its producer terminates, and
has `n_files` entries if that is given. Until then, a client that lists a `no_update` directory gets the entries as
they appear, and waits for the next one.

### Home node of a file

With several nodes, every file is held by one server, its home. By default (`create`) it is the server of the first
producer. A CAPIO-CL 2.0 file can name the node instead:

```yaml
version: "2.0"
name: my_workflow
graph:
  - result.dat:
      type: file
      producers: [writer]
      storage:
        home_node: node01   # the host name of a node running a CAPIO server
```

Producers on other nodes send the home what they write. If the named node is not connected after
`capio.location.query_timeout_ms`, the file stays on the node that produces it, and the server prints a warning.

## 2. Launch the CAPIO servers

Start one server per node. Put the settings in a YAML file, for example `capio.yaml`:

```yaml
capiocl:
  config_path: conf.json   # the CAPIO-CL file of step 1
capio:
  backend:
    selected: mtcl         # only to use several nodes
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

All the settings are described in [Server configuration](configuration.md). To start a server without a CAPIO-CL
configuration file, leave `capiocl.config_path` unset.

## 3. Launch your applications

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

## Streaming through the file system

`libcapio_posix.so` keeps the files of `CAPIO_DIR` in memory, while `libcapio_posix_fs.so` leaves them on the file
system and only coordinates who waits for what. Preload one or the other for the whole workflow, as they cannot be
mixed (the server refuses a process that uses the other one), and keep the inputs of the workflow outside
`CAPIO_DIR`, which is a working directory.

File system streaming needs `CAPIO_DIR` to exist, on a file system that the nodes share. Each server streams through
one directory: its `capio.root` if given, else the `CAPIO_DIR` of its first `libcapio_posix_fs.so` process (the server
prints a warning). It refuses a `libcapio_posix_fs.so` process whose `CAPIO_DIR` is another directory. The commit tokens
and, by default, the `on_close:N` counters are kept in that directory.

## Examples

[High-Performance-IO/IO-pattern-benchmarks](https://github.com/High-Performance-IO/IO-pattern-benchmarks) contains
producer, consumer and producer-consumer applications that exercise different file access patterns and workflow
topologies, with a CAPIO-CL configuration and a script to run them on CAPIO.
