# Running Linux programs

`bin/linux FILE [ARGUMENT...]` runs a 32-bit x86 Linux program. So far: static
programs at a fixed address that make their system calls through `AT_SYSINFO`
and need no C library (`Src/user/linux/tests/sysinfo.c`).

`linux` is an ordinary QOS program (`Src/user/linux/`), and the Linux program
runs inside it, in its address space, with its rights. Nothing protects the
two from each other; QOS is protected from both as from any program.

## How a system call goes

Linux tells each program at its start where to make its system calls: an
address in the auxiliary vector, `AT_SYSINFO`. glibc and musl call it
(`call *%gs:0x10`) instead of using `INT 0x80`. `linux` gives the address of a
function of its own, `linux_system_call_entry` (`system_calls.cpp`): it keeps
the registers and calls `linux_system_call`, which does the call with libposix
(so with the modules) or answers by itself. An ordinary function call: QKernel
isn't involved until a module or a QOS system call is needed. A call that isn't
there is `ENOSYS`, reported once (`linux: no system call N`).

It runs on the Linux program's stack, and may use no x87 or SSE: a system call
keeps those registers.

## The parts

| File | What |
|---|---|
| `elf_file.cpp` | the segments into pages at their own addresses, with their protection |
| `initial_stack.cpp` | the stack as Linux's `execve` makes it, and the jump |
| `system_calls.cpp` | the entry and the calls |

Memory: `linux` is at `0x400000`, a static Linux program usually at
`0x08048000`, the heap from `0x10000000`. For the pages in between QKernel has
the system calls `MAP_PAGES` and `PROTECT_PAGES` (`qos/abi/syscall.h`,
`qos/runtime/pages.h`): never writable and executable at once, only the pages a
program mapped itself, and not once it has threads (no TLB shootdown).

## Not there yet

- `INT 0x80`, which C libraries still use before and while they set up
  `AT_SYSINFO`, for `brk` and in some rare places: QKernel answers Linux's
  numbers with `ERROR`. To be handed to the same entry.
- Thread-local storage: `set_thread_area` and a `GS` base per task.
- SSE, which glibc uses when the processor has it (`CR4.OSFXSR` is off).
- Position-independent programs, shared libraries, threads, signals, `fork`.

## Testing

`tools/make_test_disk.sh` builds `linux_sysinfo` with this machine's compiler
and puts it on the test disk: `linux /data/test/linux_sysinfo a b` prints its
arguments, checks the registers and an unknown call, and exits with 42. The same
file runs on Linux itself: `Output/linux_sysinfo a b`.
