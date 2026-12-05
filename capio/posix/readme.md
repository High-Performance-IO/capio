# Posix systemcall handlers for CAPIO

This folder contains syscall handlers for capio.

## Implement a new systemcall

For each new systemcall implemented in CAPIO, unless the
behaviour is the same of a previously added systemcall, a new file should be added in `handlers/`. The handler must have
the following signature:

```
CPResult_t(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5)
```

The arguments are those of the system call. A handler, like each function it is made of, returns the
result as the kernel gives it, the value of the call or the negated error (as `syscall_no_intercept`
does), or `CAPIO_TO_KERNEL` for a call that CAPIO does not handle and the kernel must run. See
`CPResult_t` in `utils/types.hpp`. `errno` is not used to return errors.

## Register a new capio posix handler

To be able to capture the newly implemented syscall, two things have to be done:

* Add the newly created file as an include into `capio/posix/handlers.hpp`
* In the file `capio/posix/libcapio_posix.cpp`, add the syscall number to the list that computes `CAPIO_NR_SYSCALLS`,
  and in the function `build_syscall_table()` add a new entry to the `_syscallTable` array. The index of the entry is
  the syscall that is being implemented, and the value is the pointer to the function
