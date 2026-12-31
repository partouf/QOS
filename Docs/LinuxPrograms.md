# Running Linux programs

`bin/linux FILE [ARGUMENT...]` runs an x86 Linux program of the image's width:
a 32-bit one in the 32-bit image, a 64-bit (x86_64) one in the 64-bit image
(`Docs/LongMode.md`: each image runs only programs of its own width). `sh` starts it by
itself: QKernel refuses to run such a file and says why (`LINUX_PROGRAM`), so
`mplayer film.avi` is `linux /data/bin/mplayer film.avi`, also in a
pipeline and over `ssh`. A file that doesn't say it is for Linux
(`qos/kernel/program_identity.h`) still needs `linux` in front. Static
programs at a fixed address, also with glibc: BusyBox, Doom, ffmpeg and
mplayer run (`Src/user/linux/tests/`); and dynamic ones, position-independent
with Linux's dynamic loader and shared libraries: in the 64-bit image the
build machine's own programs (Ubuntu's `bash`, `ls`, `tar`, ..., below,
"Dynamic programs"). They have threads and sockets (TCP and UDP over IPv4,
below, "Sockets"; the limits in `PosixSockets.md`).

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

It may use no x87 or SSE: a system call keeps those registers.

### In the 64-bit image

An x86_64 Linux program has no `AT_SYSINFO`: glibc and musl make every call
with the `SYSCALL` instruction (`RAX` the number, `RDI`, `RSI`, `RDX`, `R10`,
`R8`, `R9` the arguments; the result in `RAX`; `RCX` and `R11` changed, all
other registers kept). QKernel's entry for it (`Src/include/syscall.inc`, set
up per core by `syscall::prepare_core`: `EFER.SCE`, `LSTAR`, `FMASK`, and
`KERNEL_GS_BASE` pointing at the core's TSS, whose `RSP0` is the kernel stack)
builds the frame an `INT 0x80` has and goes on as that: the same
`LINUX_ENTRY`.

The entry switches to a stack of `linux`'s own, 256KB per thread
(`threads.h`, `EntryStack`), found through `GS`: QKernel keeps a `GS` base
per thread for 64-bit programs (`SET_THREAD_BASE` with 1), which Linux
programs don't use, and `linux` points it at the thread's record. Chosen
on 2026-12-24 over asking QKernel for the thread on every call: a Linux
program's stack may be far too small for `linux`'s calls (Go's goroutines
start with 2KB, next to each other, and a call that went deeper wrote into
the next goroutine's stack: esbuild's garbage collector stopped with
"traceback did not unwind completely"). Only the flags and `RAX` go on the
program's stack, below QKernel's two words; a signal handler's call made on
the entry stack stays where it is. It puts the address to go back to at `[RSP]` and the program's
`RSP` at `[RSP + 8]`, below the program's red zone (the 128 bytes below `RSP`
a function may use without moving it, which a `SYSCALL` leaves alone). The
entry (`system_calls.cpp`) keeps the x87 and SSE registers with `FXSAVE64`,
since this program's own code uses them (AVX's upper halves it leaves alone,
`Avx.md`), and goes back with `RCX` = the
address and `R11` = the flags, as Linux does. Two privilege changes more per
call than `AT_SYSINFO` in the 32-bit image.

What else differs: the call numbers (`syscall_64.tbl`) and the structures with
`long`s and pointers in them (`stat`, `rusage`, `sigaction`, `rlimit`, the
framebuffer's `fb_fix_screeninfo`); `mmap`'s offset in bytes; `arch_prctl`
(`ARCH_SET_FS`, `ARCH_GET_FS`) instead of `set_thread_area`: FS's base,
QOS's and Linux's thread-local storage alike, switched with `SET_THREAD_BASE`
as GS is in 32-bit; `clone`'s arguments in another order. `stat`, `fstat`,
`lstat` and `newfstatat` (x86_64's `struct stat`) come from `statx`.
`int $0x80` in a 64-bit program is taken as a 64-bit call (Linux would take
it as a 32-bit one; glibc and musl don't use it).

## The calls

| | |
|---|---|
| files (`files.cpp`) | `open`, `openat`, `creat`, `read`, `pread64`, `fadvise64` (advice: 0), `write`, `readv`, `writev`, `close`, `lseek`, `_llseek`, `statx`, `access`, `faccessat`, `faccessat2` (its flags ignored), `readlink`, `readlinkat`, `ioctl` (a terminal's modes and size: `TCGETS`, `TCSETS`, `TIOCGWINSZ`; on any descriptor `FIONBIO`, `FIOCLEX`, `FIONCLEX`, as libuv sets its stdio), `mkdir`, `rename`, `unlink`, `rmdir` and their `*at` forms, `chmod`, `chown` (for real on ext4, `Docs/Ext4.md`; elsewhere any owner is accepted and nothing changed: those files have none and show as the asking program's user's if its clearance may change them, else root's), `truncate`, `utimensat` (nothing set: no call of `fs` sets a file's time), `fcntl`, `dup`, `dup2`, `dup3`, `pipe`, `pipe2` (libposix's: shared with copies, so BusyBox's `sh` runs `a | b` itself), `fsync`, `fallocate` (mode 0), in 64-bit `statfs` and `fstatfs` (from `fs::space`, Linux's magic numbers: FAT `msdos`, `/tmp` `tmpfs`, `/proc` `proc`, `/dev` `devtmpfs`, QOS's own format `0x514F53`; a memfd `tmpfs`, a socket `sockfs`) |
| directories (`directories.cpp`) | `getdents64`, `getcwd`, `chdir`, `fchdir`; `openat` and the like relative to an open one |
| memory (`memory.cpp`) | `mmap2` and `mmap` (new memory in the heap; or in the pages below it for a file's contents, a chosen address or code, below; an address asked for without `MAP_FIXED` taken where it is free, as Linux does; or `/dev/fb0`), `munmap`, `mprotect`, `mremap` (in place where it shrinks; moved with `MREMAP_MAYMOVE`, also `MREMAP_FIXED` and `MREMAP_DONTUNMAP`: QOS moves no pages, so new ones are taken and what was in the old ones copied, with their rights, which `set_rights` keeps; growing in place: `ENOMEM`; Bun moves its own code so), `mincore` (`ENOMEM` below the user range and for pages not taken; 0 for reservations without memory), `msync` (nothing to write back), `arch_prctl` in 64-bit, `set_thread_area` (through QKernel's `SET_THREAD_BASE`, `Docs/Threads.md`, "Native TLS"; `GS` is shared: the program's TLS and `bin/linux`'s own, its `errno` and the C library's locks. Each system call switches to `bin/linux`'s first (`enter_own`) and back last (`leave_to_program`), a signal handler the other way round, with `SET_THREAD_BASE` only when the base differs: for a program with TLS, two more calls per system call) |
| the program (`process.cpp`) | `sysinfo` (memory: the module `memory`'s frames), `sched_getaffinity` (one processor), `getcpu` (that one, 0), `sigaltstack` (per thread; a handler with `SA_ONSTACK` runs on it), `exit`, `exit_group`, `getpid`, `gettid`, `uname` (the machine QOS's own: `i686` or `x86_64`), `time`, `clock_gettime`, `clock_nanosleep` (also the 64-bit ones), `gettimeofday`, `getrandom`, `ugetrlimit` (`getrlimit`), `prlimit64` (reading only), `getrusage`, the user and group (0) |
| copies and signals (`children.cpp`) | `fork`, `vfork`, `clone` and `clone3` (not for threads), `waitpid`, `wait4`, `kill`, `tkill`, `tgkill`, `rt_sigaction`, `rt_sigsuspend` |
| the screen (`framebuffer.cpp`, `raw_keys.cpp`; `LinuxGraphics.md`) | `/dev/fb0`: its `ioctl`s, `write`, `mmap2`; key codes from `/dev/tty` |
| sound (`sound.cpp`; `Sound.md`) | `/dev/dsp`: its `ioctl`s, `write` |
| waiting (`waiting.cpp`) | `pselect6`, also the 64-bit one; `poll`, `ppoll`; `epoll_wait`, `epoll_pwait` (its signal mask not looked at), `epoll_pwait2`: poll over what the epoll descriptor watches, the lock let go while it waits |
| events (`events.cpp`) | `epoll_create`, `epoll_create1`, `epoll_ctl`, `eventfd`, `eventfd2`: libposix's (`Src/user/compat/posix/events`, `<sys/epoll.h>`, `<sys/eventfd.h>`: kinds of descriptor; `EPOLLONESHOT`; `EPOLLET` reports again once the program read or wrote the descriptor since, or it was seen not ready; an eventfd with a count of 0 answers `EAGAIN` also when blocking, as libposix's pipes in a program); `close_range` (closing, or `CLOSE_RANGE_CLOEXEC`) is `files.cpp`'s |
| performance counters (`perf_events.cpp`) | `perf_event_open` for the program itself (`pid` 0 or its own, `cpu` -1 or 0), with `read`, `ioctl` (`PERF_EVENT_IOC_ENABLE`, `DISABLE`, `RESET`, with `PERF_IOC_FLAG_GROUP`, and `ID`) and `close`: a kind of descriptor of its own in libposix's table. Hardware events (`PERF_TYPE_HARDWARE` by Linux's own tables for AMD before family 17h and Intel's architectural events, `PERF_TYPE_RAW` with the event select's fields) on a counter of the module `perf` (`perf::claim`, read with `rdpmc`: no QOS call per read), `PERF_COUNT_SW_CPU_CLOCK` and `TASK_CLOCK` from the clock; groups (`group_fd`, `PERF_FORMAT_GROUP`, `ID`, `TOTAL_TIME_ENABLED`/`RUNNING`, the two the same: never shared in turn), `exclude_user`/`exclude_kernel`, `disabled`, `enable_on_exec`. `bin/linux` itself runs in ring 3, so its work for the program (its system calls) counts as the program's. Not: samples (`sample_period`, `EOPNOTSUPP`), other processes, a whole processor, cache events, `mmap` of the descriptor, reading from a thread on another core (`EIO`: the counter is its first core's), `inherit` (accepted; threads and children aren't counted). `ENOSPC` when the processor's counters all count other events (`Docs/Perf.md`). |
| answered, nothing to do | `set_robust_list` (for threads), `setpgid`, `prctl` (the thread's name), `rseq` (`ENOSYS`: C libraries do without) |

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
removed meanwhile don't make it skip others. Names come from `fs::entry`,
as long as they are.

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
  (`UNMAP_PAGES`), as is `mmap`'s memory, and its own are mapped; only the
  pages around the stack an `exec` runs on stay (in a copy a thread made that
  is the thread's, the program's own memory). The stack
  starts from the same place again, and `GS`, the x87 and `MXCSR` are as at a
  start.
- **A script** (`#!INTERPRETER [ARGUMENT]`) is its interpreter with the path.
- **A QOS program** can't take `bin/linux`'s place: it is started with `RUN`,
  waited for, and its exit code passed on. It has another number, and gets the
  arguments, `execve`'s environment and the working directory (an environment
  group of its own, `userenv::offer`), and
  the files that 0 to 2 lead to, by name, written at their ends, and the ends
  of pipes and named pipes they lead to (the same as `posix_spawn`:
  libposix's `files/pipe_ends.h`; a pipe's end of the wrong direction, or no
  room in fs for another stream, fails the `exec`); not other open files. A file in `/tmp` or `/dev`
  can't be passed on: those are each program's own. GNU `tar -z` runs `gzip`
  that way (`/bin/sh -c gzip`, QOS's `sh`): until 2026-12-21 the pipe wasn't
  handed on, so `gzip` read the terminal and `tar` waited (with more than a
  stream holds, it wrote forever). The copy's end goes on also when the maker
  already let go of the stream's name (`fs::connect` takes an end the starter
  holds); a stream that can't be connected fails the start (`channels`).

`bin/linux` itself lives on through it: what a program broke in its memory is
still broken for the next. Whether a file is marked executable isn't checked
(files copied onto a FAT volume elsewhere have no mark).

## fork

A copy is QOS's (`Docs/StartingPrograms.md`, "Copies of a program"), through
libposix's `fork`; `bin/linux` is copied along with the program in it. Added
here:

- `GS` and its base are the program's again, and `clone` may give the copy another
  stack. A thread or copy `clone` starts on a stack of its own gets every register
  the call had, as on Linux: in 64-bit the entry keeps `RBX`, `RBP` and `R12`-`R15`
  too (`system_calls::CalleeSaved`, below `Registers`; `children::frame_of`).
  Go's `clone` keeps the new thread's `m` and function in `R13` and `R12`: without
  them its first write after `gettid` went to a random address (esbuild,
  2026-12-24). `CLONE_VM` with `CLONE_VFORK` (glibc's `posix_spawn` and `system`)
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

At most 64 programs of one family run at a time (`RLIMIT_NPROC`; up to 256 with `setrlimit`). Threads
have no limit of their own on Linux (they count in `RLIMIT_NPROC`); on QOS
a program's `RLIMIT_NTHR` (unlimited unless its starter or a QOS program
lowers it) refuses one more with `EAGAIN`.

## Threads

A Linux program's threads are QOS's (`threads.cpp`): `clone` or `clone3`
with `CLONE_THREAD` starts one through libpthread (`pthread_create`, so it
has `bin/linux`'s own thread-local storage too), which goes on from the
system call as the caller would, with 0, on the stack it was given, with
`CLONE_SETTLS`'s base (in a 32-bit program the base of the `struct user_desc`
it points to). Each thread has a record (a node of a list that grows,
with the signals queued for it): its Linux id (`gettid`; the first
thread's is the program's number, the others count up from `0x40000000`,
above every program number), its thread bases (the program's and
`bin/linux`'s own, switched at each system call as before, now per thread),
the word `CLONE_CHILD_CLEARTID` or `set_tid_address` named, cleared and
woken when it ends (`pthread_join` waits on it). A thread's `exit` ends that
thread only; `exit_group` the program, from any thread.

- **One lock** around the system calls (`bin/linux`'s tables aren't for
  more threads at once), let go while a call waits: `futex`, the sleeps,
  `poll`, `ppoll`, `pselect6`, `rt_sigtimedwait`, a signal handler.
- **`futex`**: `FUTEX_WAIT`, `FUTEX_WAIT_BITSET`, `FUTEX_WAKE`,
  `FUTEX_WAKE_BITSET` on libposix's waits on a word (QKernel's module
  `threads`).
- **Signals to a thread**: `tgkill` and `tkill` to another thread of the
  program queue the signal for it; `rt_sigtimedwait` takes one (waiting until
  one comes or the time is up); at the end of each system call one queued for
  the calling thread goes to its handler, if the program set one (else it
  stays queued, as a blocked one would).
- **POSIX timers** (`timer_create`, `timer_settime`, `timer_gettime`,
  `timer_getoverrun`, `timer_delete`): on the clock asked for, queueing their
  signal for the thread `SIGEV_THREAD_ID` names, or the first. glibc's timers
  with a thread (`SIGEV_THREAD`) work so: its helper thread waits in
  `rt_sigtimedwait` and starts a thread for the function (vim's regex
  timeout).
- **`setitimer`, `getitimer`, `alarm`** (2026-12-23): `ITIMER_REAL` is a
  POSIX timer of its own (made at its first use) on `CLOCK_MONOTONIC` that
  raises `SIGALRM`; `alarm` sets it once, in seconds. `ITIMER_VIRTUAL` and
  `ITIMER_PROF` count the program's processor time, which QOS doesn't
  measure: refused with `EINVAL`. git's progress display ticks with it.
- **Timers' signals while the program computes** (2026-12-30, `interruption.cpp`):
  see "Timers", below.
- **`link`, `symlink`, `linkat`, `symlinkat`**: libposix's answer: what Linux
  checks first (`EEXIST`, `ENOENT`, `ENOTDIR`); a symbolic link on ext4 or a FAT
  volume mounted for every program is made (the volume keeps it,
  `Docs/FsLayers.md`, "Links"); elsewhere, and for a hard link, `EPERM`, as
  Linux's on a file system that has none (vfat).
- **`mprotect`** of the heap's pages (glibc's thread stacks and their guard
  pages) is accepted without effect: those pages stay readable and writable
  (QKernel changes rights only on pages a program mapped itself, and not
  once it has threads).
- `sigaltstack` is kept per thread: in the 64-bit image a handler with
  `SA_ONSTACK` runs on it (Go's insist: on another stack they take the
  signal for a thread of no Go's and wait for good), one without it on the
  program's stack below its red zone; in the 32-bit image every handler runs
  on the stack of the system call it comes in. `ucontext_t` stays empty.

`data/test/linux_threads` (`Src/user/linux/tests/threads.c`) tests it:
threads, joins, a mutex, thread-local values, `gettid`, a condition
variable, a timer with `SIGEV_THREAD`; in both images.

## Dynamic programs

A position-independent program (`ET_DYN`) gets its place where there is
room in the pages below the heap (`elf_file.cpp`), and so does its
interpreter (`PT_INTERP`, Linux's dynamic loader: `ld-linux-x86-64.so.2`);
the program starts at the loader's entry, with `AT_BASE` (the loader's
place), `AT_PHDR` and `AT_ENTRY` (the program's). The loader does the rest
itself: it opens the shared libraries and maps them with `mmap`.

So `mmap` (`memory.cpp`) takes the pages below the heap (QKernel's
`MAP_PAGES`, up to `0x10000000`, `bin/linux`'s own image there left alone),
in 64-bit above 4GB first (to `0x800000000000`, `LongMode.md`; there the
program and its loader go too)
for what needs them: a file's contents (read into the pages: a private copy;
`MAP_SHARED` only read-only, as nothing goes back to the file), a chosen
address (`MAP_FIXED`: what was there of the program's is given back first;
`MAP_FIXED_NOREPLACE`), or code (`PROT_EXEC`, read-only then). `PROT_NONE`
is read-only (QOS has no pages without rights). Plain new memory still
comes from the heap. A library's pages are its own in each program: no
sharing between programs as QOS's own `lib/` has.

The libraries: Linux's directories of them, `/lib`, `/lib64`, `/usr/lib`
and `/usr/lib64`, are those in `/data/linux` for a Linux program
(`files::LINUX_ROOT`, `files.cpp`); QOS's own `lib/` holds QOS's. A
program of the build machine runs once its loader and libraries are there,
as on that machine: `/data/linux/lib64/ld-linux-x86-64.so.2` and what
`ldd PROGRAM` lists in `/data/linux/lib/x86_64-linux-gnu`. Onto the E-350
(directories with BusyBox, files with `probe.py`):

```
ssh e350 'busybox mkdir -p /data/linux/lib64 /data/linux/lib/x86_64-linux-gnu /data/linux/usr/bin'
tools/probe.py HOST --put /lib64/ld-linux-x86-64.so.2 data/linux/lib64/ld-linux-x86-64.so.2 --executable
tools/probe.py HOST --put /lib/x86_64-linux-gnu/libc.so.6 data/linux/lib/x86_64-linux-gnu/libc.so.6
tools/probe.py HOST --put /usr/bin/bash data/linux/usr/bin/bash --executable
```

`pkg install ubuntu:NAME` puts Ubuntu's own packages there, with the
libraries they need (`Packages.md`, "Ubuntu's packages").

Programs installed in `/data/linux/usr/bin` are found by name: it is last in
the `PATH` every environment group starts with (the module `userenv`), so
QOS's own programs of the same name (`ls`, `cat`) come first.

No `/etc/ld.so.cache` (QOS's `etc/` hasn't one): the loader looks in its
default directories. Its choice of code by the processor (glibc's ifuncs)
looks at what the system switched on: AVX too, where the processor has it
(`Avx.md`).

Tried (2026-12-19), Ubuntu 24.04's programs and libraries (glibc 2.39)
unchanged: in QEMU `true`, `echo`, `cat`, `ls -l` (libselinux, PCRE2),
`sha256sum` (libcrypto), `grep`, `sed`, `sort`, `wc`, `find`, `gzip` (its
output unpacks to the file), `bash` with a loop, a pipe, `$(...)` and
programs started by `exec`; on the E-350 the same and `tar` (an archive
made and listed). What they ask for that isn't there: `statfs`, `socket`,
`mincore`, `openat2`; they do without.

Ubuntu's `ldd` (a bash script: glibc's loader run with
`LD_TRACE_LOADED_OBJECTS=1`) runs unchanged with `bash` and its `libtinfo`
in `/data/linux` (2026-12-20, QEMU): `bash /data/linux/usr/bin/ldd PROGRAM`
lists the libraries and their addresses (no `linux-vdso.so.1`: there is
none). Its first line, `#!/bin/bash`, isn't found (`/bin` isn't one of the
directories in `/data/linux`), so it is started through `bash`.

vim 9.1 (Ubuntu's `vim`, with Python 3.12 linked in) runs on the E-350 with
its libraries and `vim-runtime` in `/data/linux` (unpacked there with the
build machine's `gzip` and `tar --no-same-owner`): `defaults.vim`, its
timer thread, editing and writing a file.

git 2.43 (Ubuntu 24.04's, unchanged) runs from `/data/linux` (2026-12-23,
QEMU): `/usr/bin/git`, the same file as `/usr/lib/git-core/git` (git starts
its own commands from there), `git-remote-http` and `git-remote-https`
(clones over HTTPS, with libcurl-gnutls), the loader and the 31 libraries
`ldd` lists for those, about 29MB (`Output/ports/git-linux/stage`, put with
`sftp`). `git init`, `add`, `commit`, `log`, `status`, and `git clone` of a
repository from GitHub over HTTPS. The CA bundle with `-c
http.sslCAInfo=/data/etc/ssl/cert.pem` (GnuTLS looks for
`/etc/ssl/certs/ca-certificates.crt`), or in `GIT_SSL_CAINFO` (QOS's `sh` has
`VAR=value command` since 2026-12-24). Without `/usr/share/git-core/templates`
`git init` warns and goes on. `symlink` (whether the file system has links)
and `link` (an object put into place by a hard link) got `EPERM` then, so git
wrote links as files (`core.symlinks` false) and puts objects in place with
`rename`, as on vfat. On ext4 and FAT volumes `symlink` works since
2026-12-24, at a path relative to a directory the program changed to (as a
clone's are) since 2026-12-30; `setitimer` ticks its progress display (until
2026-12-23 these three were missing: "linux: no system call 88", 86, 38).

## The parts

| File | What |
|---|---|
| `execution.cpp` | running a file, at the start and by `exec` |
| `elf_file.cpp` | checking the file; the segments into pages, at their own addresses or (position-independent) where there is room, with their protection; the interpreter |
| `initial_stack.cpp` | the stack as Linux's `execve` makes it, and the jump; the argument and environment strings one after another in one block, as Linux has them (libuv's process title clears the room from `argv[0]` to the last argument's end: with a heap block per string that overwrote `bin/linux`'s heap, npm crashed, 2026-12-24) |
| `system_calls.cpp` | the entry and the calls |
| `socket_streams.cpp` | sockets as the standard streams of a QOS program |
| `tracing.cpp` | `--trace`, `LINUX_TRACE`: a line per system call (below, "Tracing") |

Memory: `linux` is at `0x400000`, a static Linux program usually at
`0x08048000`, the heap from `0x10000000`. In the 64-bit image `linux` is far
away, at `0x7F0000000000` near the top of the lower half, with its heap
right after it (2026-12-20, `KernelAddressSpace.md`, "bin/linux's own
layout"): linked there (`-Wl,-Ttext-segment`, which `Src/user/user.ld`
takes; `Src/user/linux/CMakeLists.txt`) as position-independent code with
the libraries built so too (`build_pic_libraries`, `tools/build_lib.sh`:
`linux-libraries.ld` instead of `-lc`; `-Wl,--no-relax`). The Linux
program has the low range from `0x10000` to the threads' stacks
(`0xC0000000`; `memory::PAGES_END`) and above 4GB what lies below `linux`
(`memory::HIGH_END`): a program linked at `0x200000` (lld's default) loads,
and one of 375MB from there (Claude Code's musl build). For the pages in between QKernel has
the system calls `MAP_PAGES`, `PROTECT_PAGES` and `UNMAP_PAGES` (`qos/abi/syscall.h`,
`qos/runtime/pages.h`): never writable and executable at once, only the pages a
program mapped itself, and not once it has threads (no TLB shootdown).

## Sockets (2026-12-19)

`Src/user/linux/sockets.cpp`: Linux's socket calls (x86_64's own numbers;
i386's `socketcall` and its direct calls 359-373, `sendmmsg`, `recvmmsg`) on
libposix's sockets, whose constants and `sockaddr_in` are Linux's: IPv4,
TCP and UDP (`PosixSockets.md`), and `AF_UNIX` streams (libposix's local
sockets on `fs`'s: `connect` at once, without `begin_connect`); IPv6 and
netlink sockets fail with `EAFNOSUPPORT` (glibc's `getaddrinfo` copes).
Translated: `msghdr` and `mmsghdr` (Linux's `size_t` lengths), their
control data (`SCM_RIGHTS` only, anything else `EINVAL`: Linux's `cmsghdr`
has a `size_t` length, so in 64-bit its data starts at 16 where libposix's
starts at 12 + padding; descriptors that don't fit are closed and
`MSG_CTRUNC` set; `MSG_CMSG_CLOEXEC` marks them), the timevals of
`SO_RCVTIMEO`/`SO_SNDTIMEO` (i386's 32-bit ones and `_NEW` 64-bit ones),
`SOCK_CLOEXEC`. A call that waits (connect, accept, receiving, sending, and
`read`/`write`/`readv`/`writev` on a socket) is tried without waiting under
the lock around the system calls, then waited for on the socket without it
(`netsockets::wait`), so the program's other threads go on; `connect`'s
handshake runs without the lock between libposix's `begin_connect` and
`end_connect` (`compat/posix/sockets.h`). `poll`/`select` hold the lock only
for looking (`compat/posix/readiness.h`), no longer for the wait. Tried:
BusyBox `wget` (an HTTP download, checked), `nslookup` (UDP) and `nc -l`
(accept), 32-bit in QEMU and 64-bit on the E-350; `data/test/linux_unix`
(`Src/user/unixtest/unixtest.c` built for Linux: a memfd and a socket
passed between two programs, `SharedMemory.md`), 32- and 64-bit. Not yet: a signal ends no
wait of a socket call (`EINTR`), `ioctl`'s `FIONREAD`.

## Timers

`alarm`, `setitimer` and `timer_settime` also interrupt a program that makes
no system calls (`openssl speed` computes until its alarm says stop). In the
64-bit image; in the 32-bit one the handler runs at the next system call, as
everywhere before 2026-12-30.

- At the end of each system call `bin/linux` asks QKernel to interrupt the
  thread when the next timer expires whose signal it would get
  (`INTERRUPT_AT`; asked again only when that time changes).
- The interrupt arrives at `linux_interrupted_entry`: on the thread's entry
  stack, nothing written to the program's. It keeps every register, AVX's
  too, runs the handler as the end of a system call would, and goes back
  with `IRETQ`.
- If it arrives while `bin/linux` itself runs, it does nothing there: the end
  of that system call looks at the timers.
- A timer's signal without a handler ends the program (128 + the signal), an
  ignored one is dropped. A copy (`fork`) has no timers.
- A signal for the whole program goes to the first thread if that is in a
  system call, else to the thread whose interrupt came.
- An alarm ends `poll`, `select`, `epoll_wait` and `sigsuspend` with
  `EINTR`. **Not** `nanosleep`, `futex`, or a `read` or socket call that
  waits: the handler runs when they are done.
- Another thread can't be interrupted while it computes (`tgkill`,
  `pthread_kill`; `OpenWork.md`).
- A handler left with `siglongjmp` leaves about 1.3KB of the entry stack
  (256KB) in use each time.
- `times` gives the time since the program started, as `getrusage` does.

`data/test/linux_alarm` (`Src/user/linux/tests/alarm.c`) tests it.

## Not there yet

- Removing a directory on QOS's own volume (on the FAT32 data partition an empty one goes, `rmdir`, since 2026-12-20).
- `/proc/meminfo` and the like; `statfs` in the 32-bit image;
  writing a mapped file back (`MAP_SHARED` with `PROT_WRITE`).
- Signals from another program: only `END` reaches one (`kill` of
  another process ends it, if it is one the caller started); a child
  can't signal its parent (`( kill -INT $$ ) &`: `EPERM`).
- A QOS program started from a Linux program (`/bin/ls` from bash) gets its
  pipes as fs streams (above), but not its `/tmp`. The `claude` script puts
  Ubuntu's programs (`/data/linux/usr/bin`) first in `PATH`; `/tmp` would
  go with `fs::inherit`.
- `mknod` with `S_IFIFO` (`mkfifo`).

## Waiting, terminals, children (2026-12-20)

- **Never waiting under the lock:** `read` and `write` (pipes, eventfds,
  terminals, streams) and the socket calls go through
  `waiting::unlocked_while_waiting`: tried non-blocking, and while that
  says `EAGAIN` on a descriptor the program didn't make non-blocking, the
  lock around the system calls is let go while it waits. Before, a thread
  waiting in `read` on a pipe kept every other thread out, also the one
  that would write to it (Node signals its threads through pipes: Claude
  Code hung).
- **Signal masks** per thread (`rt_sigprocmask`): a blocked signal stays
  queued until it isn't; during a handler its signal and `sa_mask` are
  blocked (unless `SA_NODEFER`); a signal to the whole program (`SIGCHLD`)
  goes to a thread that doesn't block it. Without them libuv's signal lock
  (a pipe: one byte taken to lock) deadlocked when `SIGCHLD` came into a
  handler that held it.
- **`SIGCHLD`** comes while the program waits in `poll`, `epoll_wait`,
  `select` or `sigsuspend` (`children::note_ended`, looked at every 10 ms
  while children run): the wait ends with `EINTR`, the handler runs.
  libuv learns of its children's ends that way.
- **The terminal's modes** belong to the program that set them
  (`channels`): a child that inherits the terminal and ends no longer
  puts a raw terminal back into line mode.
- **`/dev/tty`** is a copy of the standard input; opened with `O_NONBLOCK`
  (or set so with `fcntl`), `bin/linux` keeps that for it alone and
  answers `EAGAIN` when nothing was typed (Claude Code drains it on exit).
- **`/dev/fd/N`, `/proc/self/fd/N`, `/dev/stdin|stdout|stderr`:** open
  (a copy of the descriptor), `stat`, `access`, `readlink` (bash's `<(...)`).
- **Inode numbers** of what has no path (pipes, sockets, eventfds) come from
  its open file, shared by its copies: before, they came from the
  descriptor's number, and bash's two `<(...)` pipes (each made at 3, then
  moved) had the same one, so `diff` took them for one file.
- **A file unlinked while open** lives on until its last close (libposix:
  moved to a hidden `.u` name in its directory, removed by the last
  `close`), as the temporary files of `diff`, `sort` and `tmpfile()` need.
- **Calls added:** `sched_yield`, `sched_getscheduler`/`getparam`/
  `setscheduler`/`setparam`, `sched_get_priority_min`/`max` (ordinary
  scheduling only); `setsid`, `getsid`, `getpgid` (each program its own
  session and group); `capget` (no capabilities); `clock_getres` (1 ns);
  `io_uring_setup` and `inotify_init1` answer `ENOSYS` without a message.

## `madvise`

`MADV_DONTNEED` zeroes private anonymous memory; the frames stay the
program's. It returned 0 without doing anything until 2026-12-25: Go 1.26
hands out memory it gave back this way without clearing it, took what was
still in it for pointers, and esbuild ended with "found bad pointer in Go
heap". Not as on Linux: what a program wrote to its private copy of a file
stays. Other advice is accepted and changes nothing (`MADV_FREE` lets the
contents stay).

## Pages with threads

QKernel refuses `PROTECT_PAGES` and `UNMAP_PAGES` in a program with
threads (no TLB shootdown: another core could keep the old rights or a
freed frame). `memory.cpp` then does what is safe: `mprotect` (and `mmap`
with `MAP_FIXED`) asking for no more rights than the pages have (read only
or `PROT_NONE` on writable pages) succeeds and leaves them as they are,
the program's own protection of its own memory; `munmap` keeps writable
pages it can't give back (`kept`), free for the program, zeroed when
taken again, so no frame goes anywhere. A new anonymous map (not at a fixed
address) takes a run of kept pages big enough first, wherever its hint
was: V8 asks for every heap page at an address at random, so kept pages
were never taken again, and npm grew to 1.4GB with V8 holding 30MB (fixed
2026-12-24; an allocating and freeing Node now stays at its high-water
mark, about 560MB with its 150MB program file). What can't be pretended:
making pages executable (`EACCES`). Until QKernel has a shootdown
(`OpenWork.md`).

Memory across `fork` and `execve` (2026-12-31): a copy has all of its
original's memory until its `execve`, so starting a program from one of
2.5GB needs 2.5GB free for a moment, else `ENOMEM` (Node: `spawn ENOMEM`).
Nothing else limits its size in 64-bit: `RLIMIT_AS` is unlimited by default (the
user's choice; it was the 32-bit user range, 3.5GB, and only a copy was checked
against it). A program can still set a lower one.
What stays after the `execve` is only the new program's: in 64-bit a private
anonymous `mmap` gets pages of its own, not libposix's heap (which is never
given back; `MAP_32BIT` still takes it), and a copy that runs a QOS program,
which waits to pass its exit code on, gives its memory back first.

A QOS program that `execve` runs gets the caller's standard streams as paths:
files, terminals, pipes. A socket has no path, and node gives the programs it
starts sockets: `bin/linux`, which waits for the program, puts a pipe in between
and carries the data (`socket_streams.cpp`; `linux_qosexec` tests it), until the
program has ended and its output is read to the end. Descriptors marked
close-on-exec are closed as soon as it runs. Each program has a `/tmp` of its own
(`FsLayers.md`), so a file for a QOS program goes elsewhere: `TMPDIR` in node.

`munmap` of pages in the page areas asks libposix only whether they are a
shared memory map (`shared_memory::unmap`), not its `munmap`, which says 0
for any address it doesn't know.

## Tracing

`linux --trace[=WHICH] FILE ...`, or `LINUX_TRACE=WHICH` in the environment
(kept by the program's copies and `exec`): every system call of the Linux
program that `WHICH` names gets a line once it returns, as strace prints
them, on QOS's error stream (not the program's descriptor 2): its number,
its six argument registers in hex, the result (an error as `-N`). `WHICH`:
`all` (also without `=`), `failed` (only calls that return an error), or
call numbers separated by commas (`9,10,11`: `mmap`, `mprotect`, `munmap`
in 64-bit). A call that doesn't return (`exit_group`) has no line.
Every line names its thread (`[id]`: the program's number for the first);
`read` and `write` show their first 48 bytes; with `all` or numbers a line
also as each call starts (`[id] > N(...)`), so the last line of a thread
that hangs names the call it waits in; a thread that waits more than 2 s for
the lock around the calls says who holds it, in which call. `tracing.cpp`, no rebuild needed.

## Testing

`tools/make_test_disk.sh` builds these programs with this machine's compiler and
puts them on the test disk. For the 64-bit one (`QOS_64=1`), x86_64 builds:
`linux /data/test/linux_syscall a b` (every call a `SYSCALL`; checks that a
call keeps the other registers, the red zone and `XMM0`, `brk`, `mmap`,
`arch_prctl`), and `linux_glibc`, `linux_exec`, `linux_dup`, `linux_fork`,
`linux_fb`. For the 32-bit one: `linux /data/test/linux_sysinfo a b` (every call
through `AT_SYSINFO`) and `linux /data/test/linux_int80` (every call an
`INT 0x80`; also `brk` and `mmap2`). Both check what they do and exit with 42.
`linux_mremap` (`mremap.c`) checks `mremap`: shrinking in place, moving with what is in it, and code moved as Bun moves its own (aside with `MREMAP_DONTUNMAP`, then onto a reservation with `MREMAP_FIXED`) and called there.
`linux_reserve` (`reserve.c`): reserved address space belongs to who reserved it, also over pages kept from an earlier unmap.
`linux_advise` (`advise.c`): `MADV_DONTNEED` zeroes a program's own anonymous memory, not a file's or shared memory.
`linux_jit allowed UNSIGNED_PROGRAM...` and `linux_nojit refused` (`jit.c`): memory writable and executable at once, in a program signed for it and in one signed without (`Signing.md`).
`linux_glibc` is a static glibc program that checks files, errors, time,
random bytes and limits through the C library (also `setitimer` with
`SIGALRM`, `alarm`, and links refused with `EPERM`). `linux_exec` replaces itself with `execve` 33
times and checks what stays and what doesn't. The same files run on Linux
itself: `Output/linux_sysinfo a b`, `Output/linux_int80`,
`Output/linux_glibc`, `Output/linux_exec`, `Output/linux_forktest` (`linux_fork`
there: `fork` and waiting).

Node.js (2026-12-20): the official build of Node 24.15 (glibc, dynamic; its
libraries `libstdc++`, `libgcc_s`, `libdl`, `libpthread`, `libm`, `libc`
in `/data/linux/lib/x86_64-linux-gnu`, as `ldd` lists them) runs with
`--jitless`, in QEMU and on the E-350: `linux /data/node/node --jitless
SCRIPT`. Without it V8 asks for a code range of 512MB, writable and
executable at once, which only a program signed for it gets ("Node with
its JIT", below); the other
rights it takes away are left as they are (below, "Pages with threads").
Claude Code 2.1.112, the last one published as JavaScript (`cli.js` of
the npm package `@anthropic-ai/claude-code`; later ones are Bun
executables, whose x64 build needs SSE4, which the E-350 lacks) prints
its version: `linux /data/node/node --jitless /data/cc/cli.js --version`.
Node 26.15.1 (2026-12-24, the official `node-v26.15.1-linux-x64.tar.xz`
unpacked on `/data`; besides `linux-runtime` it needs `libstdc++`,
`libgcc_s` and `libatomic`: the package `linux-gcc-runtime`): `node
--version`, scripts and npm 11.21.3 (`node --jitless
lib/node_modules/npm/bin/npm-cli.js --version`; `bin/npm` is a link in
the archive) run with `--jitless`. Its compile
cache writes with `pwritev` (296): `preadv`, `pwritev` and their `2` forms
are there since (`files::read_parts_at`, `write_parts_at`: offset -1 the
descriptor's position, `RWF_HIPRI` and `RWF_NOWAIT` taken as hints,
`RWF_DSYNC`/`RWF_SYNC` an `fsync` after the write, others `EOPNOTSUPP`).

Node with its JIT (2026-12-25, Node 26.15.1 in QEMU): install the package
`nodejs` (`sudo pkg install nodejs`; the ports `nodejs` and
`ports/linux-runtime/build.sh`, signed). By hand: sign `node` with
`qossign sign --allow-jit KEY node` and its loader and libraries with
`qossign sign KEY FILE...` (`Signing.md`, "The permission for a JIT
compiler"), and start it: `linux /data/node/node --single-threaded SCRIPT`.
One that isn't signed for it stops as it starts, unless it gets
`--jitless` (also as `NODE_OPTIONS=--jitless`, which was in every
program's environment until 2026-12-25).
With `--single-threaded` (or `--no-concurrent-recompilation
--no-concurrent-sparkplug`) V8 compiles on the thread that needs the code;
by default on another, which shares the main thread's core and gets its
turn only when that rests.

| | default | `--single-threaded` | `--jitless` | Linux, default |
|---|---|---|---|---|
| a loop of integers | 145-182 ms | 49 ms | 788-823 ms | 45-57 ms |
| 400 functions, regular expressions, JSON | 185-237 ms | 93-98 ms | 228-229 ms | 65-87 ms |

`npm --version` takes about 1 s with each. A Node that Node starts itself
has its JIT too (`fork` and `execve`). Not tried on the E-350.

A program made by others: Ubuntu's 32-bit BusyBox (`apt-get download
busybox-static:i386`, unpacked with `dpkg-deb -x`, 272 tools in one static
file; for the 64-bit image `busybox-static` of amd64, `Output/ports/busybox64`).
For the E-350 BusyBox 1.36.1 is built here (`QOS_64=1 QOS_CPU=e350
ports/busybox/build.sh`: its default configuration without `tc`, static,
gcc 16.2, `-march=btver1`), reading in pieces of 64KB as Ubuntu's: with the
default 4KB `md5sum` took 0.89 s of CPU time for 33MB instead of 0.38 s,
each read being a system call through `bin/linux`. Against Ubuntu's on the
E-350: `md5sum` 0.37 s against 0.39 s, `sha256sum` 0.95 s against 0.94 s,
`gzip` 0.82 s against 0.96 s. Tried: `ls`, `cat`, `cp`, `mv`, `rm`, `mkdir`, `touch`, `find`, `grep`,
`sed`, `awk`, `sort`, `wc`, `head`, `md5sum`, `cmp`, `tar`, `stat`, `du`, `date`,
`uname`, `id`, `seq`, `sleep`, `gzip`, `dd`, and `sh -c` with its own tools, `>` and
`>>`; scripts with subshells, programs one after the other, in a loop with `>`,
and in the background with `wait`.
