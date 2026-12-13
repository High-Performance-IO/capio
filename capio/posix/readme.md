# Posix systemcall handlers for CAPIO

This folder contains syscall handlers for capio.

## Implement a new systemcall

The work of each system call is done by the classes of `handlers/` (declarations) and `src/` (code), one for each domain.
`CapioSyscallAdapter` (`handlers/capio_syscall_adapter.hpp`) is the level above them: for each system call it has a
member with the following signature:

```
CPResult_t(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5)
```

The arguments are those of the system call. The member casts them and calls the class. It returns, like each function
the handler is made of, the result as the kernel gives it, the value of the call or the negated error (as
`syscall_no_intercept` does), or `CAPIO_TO_KERNEL` for a call that CAPIO does not handle and the kernel must run. See
`CPResult_t` in `utils/types.hpp`. `errno` is not used to return errors.

## Register a new capio posix handler

To capture a new system call:

* Add the public member that does the work to the class of its domain
* Add to `CapioSyscallAdapter` a member named after the system call, which casts the arguments and calls it
* Add the system call number to the list that computes `CapioSyscallAdapter::nrSyscalls`, and in
  `buildSyscallTable()` a new entry of the table: the index is the number of the system call, the value is the member
