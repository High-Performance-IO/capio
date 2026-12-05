# Upgrading and known limitations

## Upgrading from CAPIO 1.0

CAPIO 2.0 is not a drop-in replacement for 1.0. Check your launch scripts:

- The server is configured with a YAML file and `-o KEY=VALUE` (see [Server configuration](configuration.md)),
  in place of the command line options of 1.0 such as `-c conf.json`.
- `CAPIO_DIR` is only read by the applications. Give `capio.root` to the server if it must keep files on disk.
- MPI is no longer required, and servers do not need to be started with `mpiexec` unless they use the `mpi` or
  `mpisync` backend.
- Configuration files are handled by [CAPIO-CL](https://github.com/High-Performance-IO/CAPIO-CL).
- Logging is provided by CALF: use `CALF_LOG_DIR` and `CALF_LOG_PREFIX`.

## Known limitations

- With several nodes, a file is held by one server, its home: the one of its first producer. Data written to it on
  another node is not sent to the home, so readers do not see it. Run all the producers of a file on the same node.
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
