# Chrome on QOS

Investigation (2026-12-20): what Google Chrome, with a window, needs to run
on QOS as a Linux program (`bin/linux`, `LinuxPrograms.md`) and a client of
QOS's Wayland server (`Wayland.md`). Measured on the build machine, not on
QOS: Chrome 154.0.8037.97 (`/opt/google/chrome/chrome`) with
`--ozone-platform=wayland --no-sandbox`, against Weston 14.0.1 built with
only its headless backend and the kiosk shell (`Output/ports/weston/build`,
no `wl_seat`, no `zwp_linux_dmabuf`), traced with `strace -f` and
`WAYLAND_DEBUG=1` (`Output/ports/chrome/`, not in the tree).

## The program

- `chrome` is 294MB, with 87 shared libraries (glib, gio, nss, cups, dbus,
  atk, X11 and xcb, cairo, pango, harfbuzz, fontconfig, freetype, gbm,
  drm, udev, alsa, gnutls, krb5, ...): 437MB in `/opt/google/chrome` alone.
  All would go into `/data/linux` as the other dynamic programs' do.
- It re-executes itself (`/proc/self/exe`) for its other processes:
  zygotes, renderers, utilities (the network service), the GPU process;
  `chrome_crashpad_handler` beside it (left out with `--disable-breakpad`
  `--disable-crash-reporter`).
- Pictures through `wl_shm` when the server offers no `zwp_linux_dmabuf`:
  it drew its window that way against headless Weston, rendering in
  software. Fonts through fontconfig (`/etc/fonts`, font files).

## Wayland

Chrome bound `wl_compositor` (4 and 5), `wl_subcompositor` 1, `wl_shm` 1,
`xdg_wm_base` 5, `wl_output` (3 and 4), `wl_data_device_manager` 3,
`wp_viewporter` 1, `wp_presentation` 1, `wp_single_pixel_buffer_manager_v1`
1, `zxdg_output_manager_v1` 2, `zwp_pointer_constraints_v1` 1,
`zwp_relative_pointer_manager_v1` 1. Its requests: surfaces, regions,
pools grown with `resize`, buffers, damage, frame callbacks,
`wp_presentation.feedback` per frame, a subsurface (`set_position`,
`set_desync`), viewports, xdg toplevels with title, app id, min/max size
and window geometry, `ack_configure`. It ran without a seat.

What QOS's server has of that: `wl_compositor`, `wl_shm`, `xdg_wm_base`,
`wl_output` (`Wayland.md`, "Built"). Missing: `wl_subcompositor`,
`wl_data_device_manager`, `wp_viewporter`, `wp_presentation`,
`wp_single_pixel_buffer_manager_v1`, `zxdg_output_manager_v1`, the pointer
protocols. Which of them Chrome refuses to start without was not measured
here (Weston offers them all); `wl_subcompositor` it used for a surface of
its window.

## System calls

Of the 118 kinds of system call the windowed run made, `bin/linux` (64-bit
table, `Src/user/linux/system_calls.cpp`) had no entry for these when this was
measured (count in the run). There since: `epoll`, `eventfd2`,
`statfs`/`fstatfs`, `sched_*`, `faccessat2`, `mremap`, `symlink`, `setsid`:

| call | count | what for |
|---|---|---|
| `epoll_wait`, `epoll_ctl`, `epoll_create1` | 51316, 982, 111 | every thread's message loop (libevent, Mojo) |
| `eventfd2` | 153 | waking those loops |
| `fdatasync` | 354 | the profile's databases (SQLite, LevelDB) |
| `fstatfs`, `statfs` | 265, 37 | file systems, shared memory checks |
| `setpriority`, `getpriority`, `sched_yield`, `sched_get*` | 258, 8, 69, 4 | thread priorities |
| `faccessat2` | 125 | file checks |
| `restart_syscall`, `rt_sigreturn` | 55, 28 | signals |
| `inotify_init`, `inotify_add_watch` | 2, 46 | watching files (`/etc/resolv.conf`, ...) |
| `capset` | 31 | dropping capabilities |
| `mremap` | 25 | growing mappings |
| `symlink`, `flock` | 19, 6 | the profile's lock |
| `getresuid`, `getresgid`, `setsid`, `pkey_alloc`, `landlock_create_ruleset` | few | sandbox and checks (answered with errors on Linux too) |

Beyond the table:

- **`AF_UNIX` with `SOCK_SEQPACKET`**: 50 `socketpair`s of that kind (Mojo's
  channels between processes), next to 88 streams; libposix's local
  sockets have it since 2026-12-20 (`PosixSockets.md`). File descriptors passed
  with `SCM_RIGHTS`: about 1200 messages (that exists, `PosixSockets.md`).
- **Shared memory**: 312 `memfd_create("shared-memory-region")` and more,
  passed between processes (exists, `SharedMemory.md`).
- **`/proc`**: `/proc/N/task/N/status` (1160 opens), `/proc/N/task`,
  `/proc/self/fd/N`, `/proc/N/stat`, `/proc/N/status`, `/proc/self/maps`,
  `/proc/self/cmdline`, `/proc/stat`, `/proc/N/statm`, `/proc/N/clear_refs`;
  QOS's `/proc/self` has `exe` only (`FsLayers.md`), `bin/linux` adds
  `/proc/self/fd/N`.
- **Copies**: `fork` (zygote) and `clone` with `CLONE_VFORK`, then `execve`
  of `/proc/self/exe`; `bin/linux` has both (`LinuxPrograms.md`, "fork").

## Threads and processes

The deciding numbers. Tasks alive at once (threads and processes, from the
trace):

| run | peak | after 18 s |
|---|---|---|
| default switches | about 300 | about 200 |
| `--no-zygote --disable-gpu --in-process-gpu --disable-extensions --disable-background-networking --disable-component-update --disable-sync --renderer-process-limit=1`, features off | about 120 | about 60, in 8 processes (4 renderers, 4 utilities) |
| also `--single-process` | crashed (SIGSEGV) | |

What happens to a Linux thread on QOS: `clone`/`clone3` with
`CLONE_THREAD` becomes `pthread_create` with the default attributes
(`Src/user/linux/threads.cpp`), since 2026-12-24 `LIGHT` and `START_ANYWAY`: a
task on a shared core (`HEAVY` before: a free core of its own if there was one;
`Src/cpp/kernel/processors/threads/detail/placement.cpp`). QKernel's tables of
threads, waiters, tasks and programs, libpthread's and `bin/linux`'s
thread tables grow since 2026-12-20 (`Threads.md`; `data/test/manythreads`:
100 threads waiting at once on one shared core). What stays fixed:

- 64 thread stacks per program from `threads::allocate_stack`, which
  libpthread (so `bin/linux`) takes each thread's from: 4MB slots in
  `0xC0000000`..`0xD0000000` (`qos/kernel/program.h`);
- the kernel's stack area (`qos/kernel/stacks.h`, 8MB): 28KB for each
  task of a shared core, so about 290 tasks in all;
- 64 freed kernel stack slots kept for reuse (`FREED_SLOTS`).

With its default switches Chrome has about 200 threads alive at once (a
few tens per process). Not measured: how its threads run as tasks
sharing one core.

## Memory: where a program's pages may go (2026-12-20)

The first part is from before the space above 4GB and the reservations, which
the end of this section has.

Tried on QOS (64-bit, QEMU, 4GB): Chrome and its libraries on a 1GB data
partition (`/data/linux/chrome`, `/data/linux/lib/...`), started through
`bin/linux`: refused at once, "no room for it at its addresses" (exit
126). Its segments span 0x11b88464 bytes (284MB, position-independent).

What QOS gives a program's address space (`qos/kernel/program.h`,
`qos/abi/syscall.h`; the user range `0x400000`..`0xE0000000` in both
images):

- **Pages a program maps** (`MAP_PAGES`, `PROTECT_PAGES`, `UNMAP_PAGES`):
  only in `0x400000`..`0x10000000` (`HEAP_START`; `is_room_for_pages`,
  `program.cpp`), 252MB. The only pages that can become executable besides
  the program's and libraries'. The range comes from the first use (commit
  `99d49dd`): a static 32-bit Linux program loaded at its own addresses
  (`0x08048000`); no other reason is recorded. `bin/linux` puts the Linux
  program, its loader, its libraries and `mmap` of files or code there,
  tracked by bitmaps the size of that range (`PAGES_END`, `memory.cpp`).
- **The heap** (`GROW_HEAP`): `0x10000000`..`0xC0000000`, grown at its end
  only. `bin/linux`'s anonymous `mmap` is libposix's: `aligned_alloc` from
  the heap, zeroed at once, so every byte asked for is memory taken.
- **Nothing without memory behind it:** no reserved addresses, no pages
  without rights (`PROT_NONE` is read-only, mapped), no pages mapped on
  first touch.
- **Above 4GB:** decided for 64-bit programs (`LongMode.md`, 2026-12-19:
  "the space around it, below `0xE0000000` and above 4GB"), not built (the
  calls behind `carry_out` still take 32-bit addresses).

What Chrome asks of an address space (the build machine's trace): its
image (284MB), then about 3TB reserved without access (`mmap`, `PROT_NONE`,
anonymous): two of 1,413,119MB (`MAP_NORESERVE`), six of 32GB, four of
16GB, five of 4GB, and smaller ones; by their sizes (not checked in
Chromium's source) V8's sandbox and pointer-compression cages and
PartitionAlloc's pools. Not tried: what Chrome does when one of them fails.

So for Chrome the place of its pages matters little; what it needs is
address space beyond 4GB and reservations that take no memory until used.

Since 2026-12-20 a 64-bit program has the space above 4GB (`LongMode.md`)
and `bin/linux` puts the Linux program there: Chrome loads (at
`0x100000000`) and runs, then crashes on purpose (`IMMEDIATE_CRASH`,
`int3` at offset `0xB850E00`) with nothing printed. On the build machine
Chrome with its address space limited (`ulimit -v`) does the same below
somewhere between 64GB and 96GB, and starts (headless) from 96GB on: it
needs that much reserved, the terabyte reservations it does without. On
QOS every anonymous `mmap` is memory taken at once (libposix's heap), so
the reservations, not the addresses, stop it now.

Reservations in `bin/linux` (2026-12-20): an anonymous `PROT_NONE` `mmap`
in a 64-bit program only reserves address space above 4GB (no pages, no
memory); `mprotect` giving part of it access maps the pages it lacks
(`MAP_PAGES`, zeroed and writable: also in a program with threads; read
only or code needs `PROTECT_PAGES`, which QKernel refuses once a program
has threads); `mprotect` to `PROT_NONE` makes what it has read only (kept,
as on Linux), `munmap` gives back pages and reservation. glibc's thread
stacks come that way too (reserved, then made writable). On the way: a
thread's base (FS, `usermode::ThreadData`, `cpu::Cpu::thread_base`) was
kept in 32 bits, which cut a TLS block above 4GB.

With them Chrome gets past its reservations and prints its log
(`--disable-breakpad --disable-crash-reporter` don't keep Crashpad from
starting in this build): `bin/linux` has no `statfs` (system call 137),
and Crashpad's `socketpair` (`SOCK_SEQPACKET`) fails with `EINVAL`, after
which Chrome crashes on purpose (offset `0x6069F62`). Next in its way:
`SOCK_SEQPACKET`, then the system calls above (`epoll`, `eventfd`, ...).

## What is missing (2026-12-20)

In the order Chrome would most likely meet them. Only the first is seen on
QOS; the others are from the build machine's trace and QOS's code.

1. **`SO_PASSCRED`** (where it stops now): `SOCK_SEQPACKET` is there since
   2026-12-20 (`PosixSockets.md`), and Crashpad's `socketpair` works;
   its next `setsockopt` fails with `ENOPROTOOPT` (`socket.cc:45`), most
   likely `SO_PASSCRED`, the sender's credentials with each message
   (`SCM_CREDENTIALS`), and Chrome crashes on purpose. Work on Chrome
   stops here (the user, 2026-12-20).
2. **System calls `bin/linux` lacks** (counts from the trace): `epoll`
   (about 51,000 waits: every thread's message loop) and `eventfd2` (153)
   (both there since 2026-12-20, `LinuxPrograms.md`: poll underneath);
   `fdatasync` (354); `setpriority`/`getpriority`; `inotify`
   (`inotify_init1` answers `ENOSYS`); `capset`, `flock`; `rt_sigreturn`,
   `restart_syscall`; and a few more (`getresuid`/`getresgid`,
   `pkey_alloc`, `landlock_create_ruleset`). There since: `sched_*`,
   `faccessat2`, `mremap`, `symlink`, `setsid`, and `statfs`/`fstatfs`
   (2026-12-20; logged: the first two calls are libselinux's).
3. **`fork` in a program with threads:** there now (QKernel refused it when
   this was written): only the calling thread goes on in the copy
   (`Src/cpp/kernel/programs/program.cpp`). Chrome's browser process starts its zygotes and
   its network process by `fork` with its threads running (4 of 37 forks
   in a run), each followed at once by `execve`.
4. **Limits still fixed:**
   - file descriptors: no longer fixed (35 when this was written), 1024 by
     default (`RLIMIT_NOFILE`); Chrome's processes reach numbers above 200;
   - `RLIMIT_NPROC` 64 per family (was 8 when this was written); Chrome runs 8 processes or more;
   - 64 thread stack slots per program (`threads::MAX_STACKS`):
     libpthread takes one per Linux thread, also though its stack comes
     from a reservation;
   - the kernel's stack area (8MB, 28KB a task on a shared core: about 290
     tasks).
   The stack areas are a layout choice.
5. **Rights of pages in a program with threads:** `PROTECT_PAGES` is
   refused then (no TLB shootdown), so a reservation's pages can be made
   writable but not read only or code. V8's JIT wants its code range
   writable and executable at once: possible since 2026-12-25 for a
   program signed for it (`Signing.md`; done for Node, not tried here).
6. **`/proc`:** `/proc/N/task/N/status`, `/proc/N/stat`, `/proc/self/fd`,
   `/proc/self/maps`, `/proc/self/cmdline`, `/proc/stat` and more; QOS's
   `/proc/self` has `exe` only (`FsLayers.md`).
7. **The Wayland server:** `wl_subcompositor` (it used a subsurface),
   `wl_data_device_manager`, `wp_viewporter`, `wp_presentation`,
   `zxdg_output_manager_v1`, single-pixel buffers, the pointer protocols;
   which it can't start without isn't measured.

Not known yet: how its threads run as tasks sharing one core, its memory
(the 294MB program and each process's), how long loading takes on the
E-350.

Done on the way (2026-12-20): growing tables for threads, tasks and
programs (`Threads.md`), `RLIMIT_NTHR`, programs above 4GB
(`LongMode.md`), reservations without memory in `bin/linux` (above),
`statfs`/`fstatfs`, `fallocate`.
