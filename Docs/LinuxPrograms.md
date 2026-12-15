# Running Linux programs

`bin/linux FILE [ARGUMENT...]` runs a 32-bit x86 Linux program. So far: static
programs at a fixed address that need no C library (`Src/user/linux/tests/`).
A static glibc program gets as far as its first SSE instruction.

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

C libraries still use `INT 0x80` before they have set up `AT_SYSINFO`, and in
some rare places. `linux` gives QKernel the same entry (`LINUX_ENTRY`,
`qos/abi/syscall.h`): an `INT 0x80` with a number below `0x10000` (Linux's;
QOS's are above) goes on there, as if the program had called it, with the
address behind the `INT 0x80` on its stack. One trap more than through
`AT_SYSINFO`, the rest is the same.

It runs on the Linux program's stack, and may use no x87 or SSE: a system call
keeps those registers.

## The calls

`exit`, `exit_group`, `write`, `getpid`, `mmap2` (new memory only: no files, no
chosen address, nothing executable), `munmap` and `set_thread_area` (through
QKernel's `SET_THREAD_BASE`, `Docs/Threads.md`, choice 6): the block that `GS`
finds, where C libraries keep their thread-local storage and the address from
`AT_SYSINFO`.

`brk` is refused on purpose, the way Linux refuses it: the end of the heap
(0) doesn't move. POSIX dropped it in 2001; glibc still tries it first and then
uses `mmap` (checked on Linux with `strace -e inject=brk:retval=0`).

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

- SSE, which glibc uses when the processor has it (`CR4.OSFXSR` is off).
- Position-independent programs, shared libraries, threads, signals, `fork`.

## Testing

`tools/make_test_disk.sh` builds two programs with this machine's compiler and
puts them on the test disk: `linux /data/test/linux_sysinfo a b` (every call
through `AT_SYSINFO`) and `linux /data/test/linux_int80` (every call an
`INT 0x80`; also `brk` and `mmap2`). Both check what they do and exit with 42.
The same files run on Linux itself: `Output/linux_sysinfo a b`,
`Output/linux_int80`.
