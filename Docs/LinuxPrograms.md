# Running Linux programs

`bin/linux FILE [ARGUMENT...]` runs a 32-bit x86 Linux program. `sh` starts it by
itself: QKernel refuses to run such a file and says why (`LINUX_PROGRAM`), so
`mplayer film.avi` is `linux /data/bin/mplayer film.avi`, also in a
pipeline and over `ssh`. A file that doesn't say it is for Linux
(`qos/kernel/program_identity.h`) still needs `linux` in front. So far: static
programs at a fixed address, also with glibc: BusyBox, Doom, ffmpeg and
mplayer run (`Src/user/linux/tests/`).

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

| | |
|---|---|
| files (`files.cpp`) | `open`, `openat`, `read`, `write`, `readv`, `writev`, `close`, `lseek`, `_llseek`, `statx`, `access`, `faccessat`, `readlink`, `readlinkat`, `ioctl` (a terminal's modes and size: `TCGETS`, `TCSETS`, `TIOCGWINSZ`), `mkdir`, `rename`, `unlink`, `rmdir` and their `*at` forms, `chmod`, `chown` (to root, whose all are), `truncate`, `utimensat` (QOS keeps no times), `fcntl`, `dup`, `dup2`, `dup3`, `pipe`, `pipe2` (within the program), `fsync` |
| directories (`directories.cpp`) | `getdents64`, `getcwd`, `chdir`, `fchdir`; `openat` and the like relative to an open one |
| memory (`memory.cpp`) | `mmap2` (new memory, or `/dev/fb0`: no files, no chosen address, nothing executable), `munmap`, `mprotect`, `set_thread_area` (through QKernel's `SET_THREAD_BASE`, `Docs/Threads.md`, choice 6; `GS` is shared: the program's TLS and `bin/linux`'s own, its `errno` and the C library's locks. Each system call switches to `bin/linux`'s first (`enter_own`) and back last (`leave_to_program`), a signal handler the other way round, with `SET_THREAD_BASE` only when the base differs: for a program with TLS, two more calls per system call) |
| the program (`process.cpp`) | `exit`, `exit_group`, `getpid`, `gettid`, `uname`, `clock_gettime`, `clock_nanosleep` (also the 64-bit ones), `gettimeofday`, `getrandom`, `ugetrlimit`, `getrusage`, the user and group (0) |
| copies and signals (`children.cpp`) | `fork`, `vfork`, `clone` and `clone3` (not for threads), `waitpid`, `wait4`, `kill`, `tkill`, `tgkill`, `rt_sigaction`, `rt_sigsuspend` |
| the screen (`framebuffer.cpp`, `raw_keys.cpp`; `LinuxGraphics.md`) | `/dev/fb0`: its `ioctl`s, `write`, `mmap2`; key codes from `/dev/tty` |
| sound (`sound.cpp`; `Sound.md`) | `/dev/dsp`: its `ioctl`s, `write` |
| waiting (`waiting.cpp`) | `pselect6`, also the 64-bit one |
| answered, nothing to do | `set_tid_address`, `set_robust_list` (for threads), `rt_sigprocmask`, `setpgid`, `prctl` (the thread's name), `rseq` (`ENOSYS`: C libraries do without) |

`translation.cpp` goes between Linux's numbers and those of QOS's C library,
which has newlib's: errors above 34 (`ENOSYS` is 38 there, 88 here), some of
`open`'s flags, `AT_FDCWD`, the clocks. Structures (`statx`, the times) are
filled in in Linux's layout.

Paths: a program sees QOS's own files. All of them go through
`files::detail::place_of`, for a directory of the Linux programs' own later.
`/proc/self/exe` is the Linux program, not `bin/linux`. The working directory is
the Linux program's own, kept in `bin/linux`: QOS's is shared by the programs
of an environment group (`userenv`), so its `chdir` would move those too.

Inode numbers: QOS's files have none, but programs tell files apart by them
(`tar` took every file for the archive itself). So `statx` gives one worked
out from the path.

Directories: Linux opens one as a file and lists it by its descriptor;
libposix can't open one. So `bin/linux` keeps what each open directory stands
for, with a descriptor of libposix's on `/dev/null` as its number. The entries
are listed once, at the first `getdents64` (again after a rewind), so files
removed meanwhile don't make it skip others. Names come from `fs::entry`: at
most 44 characters.

`mprotect` works on the program's own segments (glibc locks its tables of
addresses with it once they are filled in: RELRO, and ends the program if that
fails). QKernel refuses every page that wasn't mapped with `MAP_PAGES`
(`paging::BY_PROGRAM`), so also `linux`'s own and the heap's, where `mmap2`'s
memory is: `EACCES`. `data/test/pagestest` tests what is refused.

`brk` is refused on purpose, the way Linux refuses it: the end of the heap
(0) doesn't move. POSIX dropped it in 2001; glibc still tries it first and then
uses `mmap` (checked on Linux with `strace -e inject=brk:retval=0`).

## exec

`execve` (`execution.cpp`) puts another program in the place of the running
one, with the same number, working directory and open files, except those
marked close-on-exec (libposix doesn't keep that mark, `files.cpp` does). The
file is opened and checked first; if it can't be run, nothing has changed and
the program gets the error:

- **A static Linux program**: the pages of the one before are given back
  (`UNMAP_PAGES`), as is `mmap`'s memory, and its own are mapped. The stack
  starts from the same place again, and `GS`, the x87 and `MXCSR` are as at a
  start.
- **A script** (`#!INTERPRETER [ARGUMENT]`) is its interpreter with the path.
- **A QOS program** can't take `bin/linux`'s place: it is started with `RUN`,
  waited for, and its exit code passed on. It has another number, and gets the
  arguments, the working directory (QOS's shared one, set back afterwards) and
  the files that 0 to 2 lead to, by name, written at their ends; not the
  environment or other open files. A file in `/tmp` or `/dev` can't be passed
  on: those are each program's own.

`bin/linux` itself lives on through it: what a program broke in its memory is
still broken for the next. Whether a file is marked executable isn't checked
(files copied onto a FAT volume elsewhere have no mark).

## fork

A copy is QOS's (`Docs/StartingPrograms.md`, "Copies of a program"), through
libposix's `fork`; `bin/linux` is copied along with the program in it. Added
here:

- `GS` and its base are the program's again, and `clone` may give the copy another
  stack. `CLONE_VM` with `CLONE_VFORK` (glibc's `posix_spawn` and `system`)
  gets a copy too: what it writes, the original doesn't see, so not why its
  `exec` failed.
- **One position in a file** is what Linux has for a program and its copies; in
  QOS each has its own. Without more, the programs in `for ...; done > FILE`
  overwrite each other. So a file that stands at its end at a `fork` is
  written at its end from then on, until the program moves the position
  itself (`files::prepare_for_copy`). Reading isn't covered: a copy that
  reads from a file its original reads too doesn't move it on there.
- **Signals**: none comes from outside. `rt_sigsuspend` waits for a copy to
  end and calls the handler for `SIGCHLD` (a shell's `wait`); one the program
  sends itself goes to its handler, or does what it does by itself. Another
  program is ended by any signal that would end one by itself (0, `SIGCHLD`,
  `SIGSTOP` and the like do nothing).

At most 8 programs of one family run at a time (`RLIMIT_NPROC`).

## The parts

| File | What |
|---|---|
| `execution.cpp` | running a file, at the start and by `exec` |
| `elf_file.cpp` | checking the file; the segments into pages at their own addresses, with their protection |
| `initial_stack.cpp` | the stack as Linux's `execve` makes it, and the jump |
| `system_calls.cpp` | the entry and the calls |

Memory: `linux` is at `0x400000`, a static Linux program usually at
`0x08048000`, the heap from `0x10000000`. For the pages in between QKernel has
the system calls `MAP_PAGES`, `PROTECT_PAGES` and `UNMAP_PAGES` (`qos/abi/syscall.h`,
`qos/runtime/pages.h`): never writable and executable at once, only the pages a
program mapped itself, and not once it has threads (no TLB shootdown).

## Not there yet

- Pipes a Linux program makes itself (`a | b` in BusyBox's `sh`): libposix's are
  within one program. In QOS's `sh` it works, also between Linux and QOS
  programs (`linux busybox seq 1 9 | cat`): those are standard streams
  (`Docs/FsLayers.md`, "Streams between programs").
- Removing a directory (the module `fs` can't).
- Sockets (`socketcall`), `/proc/meminfo` and the like, files in memory
  (`mmap2` of a file).
- Position-independent programs, shared libraries, threads, signals from
  another program.

## Testing

`tools/make_test_disk.sh` builds these programs with this machine's compiler and
puts them on the test disk: `linux /data/test/linux_sysinfo a b` (every call
through `AT_SYSINFO`) and `linux /data/test/linux_int80` (every call an
`INT 0x80`; also `brk` and `mmap2`). Both check what they do and exit with 42.
`linux_glibc` is a static glibc program that checks files, errors, time,
random bytes and limits through the C library. `linux_exec` replaces itself with `execve` 33
times and checks what stays and what doesn't. The same files run on Linux
itself: `Output/linux_sysinfo a b`, `Output/linux_int80`,
`Output/linux_glibc`, `Output/linux_exec`, `Output/linux_forktest` (`linux_fork`
there: `fork` and waiting).

A program made by others: Ubuntu's 32-bit BusyBox (`apt-get download
busybox-static:i386`, unpacked with `dpkg-deb -x`, 272 tools in one static
file). Tried: `ls`, `cat`, `cp`, `mv`, `rm`, `mkdir`, `touch`, `find`, `grep`,
`sed`, `awk`, `sort`, `wc`, `head`, `md5sum`, `cmp`, `tar`, `stat`, `du`, `date`,
`uname`, `id`, `seq`, `sleep`, `gzip`, `dd`, and `sh -c` with its own tools, `>` and
`>>`; scripts with subshells, programs one after the other, in a loop with `>`,
and in the background with `wait`.
