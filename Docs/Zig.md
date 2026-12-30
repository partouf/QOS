# Zig for QOS

A Zig compiler on the build machine that targets QOS: `zig build-exe -target x86-qos ...` makes a QOS program, with Zig's standard library on QOS's C library. Not a Zig that runs on QOS (that needs much more: `Docs/Build.md` has the compiler environment so far).

## Where it is

- **The sources:** `ports/zig-bootstrap-0.17.1/`, zig-bootstrap 0.17.1 (Zig 0.17.1 with LLVM, clang and lld 22.1) as downloaded, made a local git repository (not tracked by QOS's): branch `main` is the download, `qos-zig` the changes. QOS's repository has them as two patches on the download, `ports/zig/llvm.patch` and `ports/zig/zig.patch` (apply with `patch -p1` in the unpacked zig-bootstrap; make them again when `qos-zig` changes: `git diff main qos-zig -- llvm clang` and `-- zig ':!zig/.zig-cache'`):
  - **LLVM 22.1:** the OS `qos` (`i686-pc-qos`), backported from the target written for LLVM's main branch (`/opt/git/llvm-project`, branch `qos-target`): the triple, clang's target (`__QOS__`, i686, a 4-byte stack, no PIC/PIE, emulated TLS, `_GNU_SOURCE` in C++) and its driver's link (`user.ld`, `-lc`, `-lgcc`).
  - **Zig:** the OS tag `qos` and its C bindings (below).
- **The compiler:** zig-bootstrap's first two steps only (no cross-compiling of Zig itself): LLVM into `out/host` (`out/build-llvm-host`), then Zig against it (`out/build-zig-host`), giving `out/host/bin/zig`.
- **Building a program:** `Output/ports/zig/build.sh FILE.zig [-OReleaseSmall]` runs that `zig build-exe` with `-target x86-qos -mcpu=i686`, Zig's library from the source tree (`--zig-lib-dir`: changes to `std` need no rebuild), a libc file (`Output/ports/zig/libc.txt`: picolibc's headers, `Output/toolchain/lib` for `-lc`), `-T Src/user/user.ld` and `-L Output` (the modules' import libraries). The result goes onto a disk like any program: `qosfs IMAGE put -x FILE bin/NAME`.

## The OS `qos` in Zig

- **The target** (`lib/std/Target.zig`, `src/target.zig`): no version range, ABI `none`, the C types of i386 SysV; libc required (system calls go through it), but not position-independent (Zig makes every libc-only OS PIC; QOS loads programs at fixed addresses); no dynamic linker (`--no-dynamic-linker`); single-threaded by default; emulated TLS (QOS sets up no TLS segment: `__emutls_get_address` is the runtime's, `Src/user/runtime/emutls.cpp`; Zig's own is built only for Android and OpenBSD). The LLVM triple's OS is `qos`.
- **The link:** lld with `-lc` (QOS's C library, the linker script `Output/toolchain/lib/libc.so`: the runtime, libposix, picolibc, `channels`, `fs`) and `-lnetsockets -lrandomness` (every Zig program's `std.Io` holds sockets and random numbers, which libposix has on those modules; `--as-needed`; lld looks for the libc's libraries only in its directory, so `tools/make_toolchain.sh` links the two import libraries into `Output/toolchain/lib`); no start files: `_start` is the runtime's crt0, the entry point. lld's default hash style writes `DT_HASH` too, which QOS's loader reads.
- **The C bindings** (`lib/std/c/qos.zig`, and a `.qos` prong in `lib/std/c.zig`'s switches): picolibc's values as QOS's headers have them, read with `clang --target=i686-pc-qos` (macros with `-dM`, layouts with `offsetof`; `Output/ports/zig/values.sh` and `layout.c`): newlib's errno numbers, `open`'s flags, a 100-byte `struct stat` with 64-bit `dev_t`, `ino_t`, `nlink_t`, `off_t` and `time_t` (12-byte `timespec`), the clocks, `AT_*`, `poll`, signals, `mmap`, `wait`, and QOS's own sockets (`sys/socket.h`, `netinet/in.h`, `netdb.h`), checked at compile time where a layout matters. errno is the calling thread's own, through libposix's `__qos_errno()` as in picolibc's `<errno.h>` (until 2026-12-16 the one global `errno`, which is only the main thread's; tested with a Zig program in which two threads get different errors: `Output/ports/zig/errno/errnotest.zig`).

## What QOS gained for it

- **crt0** calls `main(argc, argv, envp)`, `envp` being the C library's `environ` (Zig's start code reads it; a C `main` with fewer parameters ignores it).
- **libposix**, calls Zig's `std.Io` makes (and C ports will want), each failing as POSIX allows where QOS has no such thing:
  - `vectors.cpp`: `readv`, `writev`, `preadv`, `pwritev`, `pread`, `pwrite` (in `<sys/uio.h>`, new);
  - `at_functions.cpp`: `openat`, `fstatat`, `faccessat`, `mkdirat`, `unlinkat` (`AT_REMOVEDIR`: `rmdir`), `renameat`, `readlinkat`, `fchmodat`, `utimensat` and `futimens` (no times are set: success for what exists), `linkat` (`EPERM`), `symlinkat` (links on ext4 and FAT volumes, else `EPERM`), `access`; paths from `AT_FDCWD` or a directory descriptor (`directory_descriptors.cpp`, since then);
  - `working_directory.cpp`: `getcwd`, `chdir` (the environment group's working directory, module `userenv`; relative paths are taken from it, `paths.cpp`), `fchdir`, `realpath`; `environment.cpp`: `getenv`, `setenv`, `unsetenv`, `putenv`, `environ` on the group's variables;
  - `memory_maps.cpp`: `mmap`/`munmap` of anonymous memory from the heap (page-aligned, zeroed; files as copies and memfds since then; no `MAP_FIXED`; given back in pieces, the memory is freed when all of it is);
  - `descriptors.cpp`: `dup`, `dup2`, `F_DUPFD` (several descriptors for one open file, within the program), `fsync` (fs writes through), `flock` (`ENOSYS` then, it works now: `file_locks.cpp`), `fchown` (any owner accepted, nothing changed); `files.cpp`: `fchmod`;
  - `sockets.cpp`: `sendmsg`/`recvmsg` (the buffers gathered and spread, control data only on local sockets: `SCM_RIGHTS`; `struct msghdr` in `<sys/socket.h>`), `socketpair` (`AF_UNIX` since then, else `EOPNOTSUPP`); `names.cpp`: `if_nametoindex`/`if_indextoname` (`<net/if.h>`, new; none then, the real interfaces now: `interfaces.cpp`); `time.cpp`: `clock_getres`;
  - `process.cpp`: `execve`, `setpgid`, `sigaltstack` (`ENOSYS`), and `pipe` within a program (`pipes.cpp`), `kill` (the program itself; another through the system call `END`: one it started, or started from those, ends with the programs it started, else `EPERM`), `setreuid`/`setregid` (`EPERM`), `pthread_self`.
- **C linkage:** picolibc's `<poll.h>` and `<sched.h>` declare `poll` and `sched_yield` without it (and `sched_yield` not at all in QOS's configuration), so libposix, compiled as C++, defined them as C++ functions: no C program could call `poll`. QOS's `<poll.h>` and a new `<sched.h>` (`Src/user/compat/picolibc/include`) wrap them in `extern "C"`.

## Checked (2026-12-09, QEMU)

- A Zig `main` calling `printf` (`extern fn`): 22KB, prints, exits 0.
- `std.debug.print` with formatting (the whole `std.Io.Threaded` linked in, about 390KB at `-OReleaseSmall`).
- `std.Io`: `etc/hostname` read from the disk with `Dir.readFileAlloc`, a 10000-element `ArrayList` on `std.heap.page_allocator` (`mmap`), a file written to `tmp/` (the memory layer) and read back; all values right.

## Not done yet

- Running Zig itself on QOS; `zig cc` for QOS (its clang knows `i686-pc-qos`, untried); `zig build` with a QOS target (the build runner runs on the build machine; untried).
- Starting other programs (`exec`; `posix_spawn` works in C, untried from Zig), signals from outside: `std` calls them, QOS's libposix refuses them. Directory descriptors (`openat` of a directory, iterating `std.Io.Dir`): libposix has them now, untried from Zig. Threads: `pthread_create` and `pthread_join` work from Zig (with `Output/libpthread.a` linked); `std.Thread` and `fork` are untried.
- The `std` changes as patches fit for upstream; `build.sh` and `libc.txt` live in `Output/ports/zig` (generated by hand), not yet in `tools/make_toolchain.sh`.
