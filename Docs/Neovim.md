# Neovim on QOS

Neovim 0.13.0 runs on QOS without a UI (`--headless`): Ex commands, Lua, buffers, writing files. Built with Neovim's own `build.zig` and the Zig that targets QOS (`Docs/Zig.md`), with PUC Lua 5.1 (no LuaJIT); no UI yet (below).

## Building it

The port lives in `ports/neovim/` (patches and `build.sh`); the work tree is `Output/ports/src/neovim-0.13.0` (the release archive, SHA-256 `1f2ca24d1286b611400d6db83edf46d98d67c0a52fa67d17929d5af3436e55e3`, in `Output/ports/downloads`):

1. Unpack the release into `Output/ports/src`; `zig build -l` in it fetches its packages into `zig-pkg/`.
2. Apply the patches: `neovim.patch` to the tree; `libuv.patch` to `zig-pkg/libuv-1.53.0-…` (its `build.zig`), `libuv-sources.patch` to `zig-pkg/N-V-__8AAJDFRw…` (libuv's sources), `tree_sitter.patch` and `aro.patch` to theirs.
3. `ports/neovim/build.sh`: `zig build nvim_bin -Dtarget=x86-qos -Dcpu=i686 -Dluajit=false -Doptimize=ReleaseSmall` with a libc paths file (QOS's `Src/user/runtime/include` and `Src/user/compat/*/include`, merged as links into one directory, then picolibc's headers; `Output/toolchain/lib` for `-lc`) and `Src/user/user.ld` under a name that carries a hash of QOS's libraries (Zig's cache doesn't see what `-lc`'s linker script pulls in: this relinks `nvim` when libposix or the runtime changed). Result: `zig-out/bin/nvim`, 5.6MB, importing `channels`, `fs`, `netsockets`, `randomness`. The same linker script names `libpthread.a`, which isn't part of `-lc`.
4. On a disk: `nvim` onto the QOS volume (`qosfs put -x`), Neovim's `runtime/` (22MB, 2193 files, nested directories, which the QOS format can't hold) onto the FAT32 data partition, e.g. with mtools: `mcopy -s -i IMAGE@@OFFSET runtime ::/nvim/`. Neovim finds it with `--cmd "set rtp^=/data/nvim/runtime"` (or set `$VIMRUNTIME`: programs have an environment now, untried).

## What the patches do

- **`build.zig`:** `-Dtarget-libc` and `-Dlinker-script` (set on every library and the executable built for the target, as the emscripten build does with its libc); QOS counts as POSIX in the configuration (`UNIX`, `termios`, `readv`, `uname`, ...: `posix_like`), without `dirfd`/`flock`, `forkpty` and `execinfo`.
- **libuv** (`build.zig` and its sources): a platform `.qos` like emscripten's (the `poll` backend, `posix-hrtime`, no proctitle or fsevents) and `src/unix/qos.c` (the executable's path from `/proc/self/exe`; memory, load, CPUs and interfaces unknown); `uv/posix.h` for `__QOS__`; `statvfs` rather than `statfs`; no Linux-only `struct rusage` fields; no `<ifaddrs.h>` (AIX's fallback); the thread pool runs work at once when it is submitted (one thread), its completion going through `wq_async` as a worker's would.
- **Neovim's `pty_proc_unix.c`:** for QOS a PTY module that fails `pty_proc_spawn` with `UV_ENOSYS` (no pseudo-terminals, no fork): `:terminal` and PTY jobs report it.
- **tree-sitter:** its portable `endian.h` takes `<endian.h>` on QOS; **aro** (Zig's C front end, in the `translate_c` package): the OS name `qos`.

## What QOS gained for it

On top of what Zig needed (`Docs/Zig.md`), in libposix and QOS's headers (`Src/user/compat/*/include`):

- **One-thread pthreads** (`<pthread.h>`, `threads.cpp`; since replaced by real threads, `Docs/Threads.md`: the port must be rebuilt for the new `pthread_*_t` layouts, and libuv's thread pool then really starts threads): `pthread_create` failed (`EAGAIN`); mutexes (normal, recursive, error-checking), read-write locks, once, keys, barriers of one, attributes and names work as with one thread; what would wait for another thread forever (a held mutex, joining) is `EDEADLK`; a condition variable wakes at once (a spurious wakeup) or at its deadline. **Semaphores** (`<semaphore.h>`): waiting at 0 is `EDEADLK`.
- **Pipes within a program** (`pipes.cpp`: `pipe`, `pipe2`): a descriptor kind, two ends sharing 4KB; what would block is `EAGAIN`; how libuv wakes its own loop.
- **Signals:** `sigaction` (with `SA_SIGINFO`) and `sigprocmask`/`pthread_sigmask` on libposix's signal table (QOS delivers only what `raise` raises).
- **System information:** `uname` (`QOS`, the host name, `i686`), `sysconf` (page size, descriptors, clock ticks, one processor; `_SC_NPROCESSORS_*` in QOS's `<unistd.h>`), `getrusage`, `pathconf`, `statvfs`/`fstatvfs` (from `fs::space`), protocols by name and number (`getprotobyname`).
- **Files and directories:** `scandir`, `mkdtemp`, `rmdir` (since 2026-12-20 an empty directory on the FAT32 data partition; on QOS's own volume `EACCES`), `umask`, `chown`/`lchown`, `link` (`EPERM`), `symlink` (`EPERM` then, on `/data` it works now), `dup` (then `EMFILE`, it works now), and paths with a trailing `/` (`dir/` is `dir`, as POSIX has it: Neovim's `glob` opened every directory that way).
- **Processes and terminals:** `posix_spawn` (`ENOSYS` then, it works now: `Docs/StartingPrograms.md`), `getpgrp`/`getpgid` (each program a group of its own), `setsid`, `setuid`/`setgid`/`setgroups`, `getppid`, priorities, `ttyname_r`, `ptsname`, `cfmakeraw`, `tcdrain`; `dlopen`/`dlsym` (fail, `dlerror` says why).
- **Headers:** `sys/un.h`, `sys/utsname.h`, `struct cmsghdr` and the `CMSG_*` macros, the IPv4/IPv6 multicast options and structures (`setsockopt` refuses them), `setjmp.h` with `_setjmp`/`_longjmp`.
- **Fixes:** libposix's `OPEN_MAX` is `DESCRIPTOR_COUNT` (it clashed with `<limits.h>`'s); `files.cpp`'s `MAX_PATH` is `PATH_LENGTH_MAX` (the same).

## Checked (2026-12-09, QEMU, `Output/test.img` with `nvim` and its runtime)

`nvim --headless -u NONE -i NONE --cmd "set rtp^=/data/nvim/runtime" -c "luafile /data/nvim/probe.lua" -c "qa!"`, from a temporary line in `mods/startup`: `vim.version()` is 0.13.0, `vim.uv.os_uname()` says QOS/i686/`qos`; Lua modules load from the runtime path (`glob`, `nvim__get_runtime`); a buffer edited with `:s` and `normal!`, written with `:write` to `/data/nvim/written.txt` (read back on the host: the three edited lines); `vim.json`, tree-sitter's language lookup. Exit code 0.

## Not yet

- **A UI.** Neovim's own start runs its TUI as a second process (`nvim --embed`), which libuv can't start on QOS yet (below: jobs); QOS's terminals are xterms since 2026-12-19 (colours, the alternate screen: `Docs/Editor.md`). Another way: a host Neovim attached over TCP (`nvim --headless --listen ADDRESS` on QOS, `nvim --server ADDRESS --remote-ui` on the host: QOS has TCP).
- **`$HOME` and `$VIMRUNTIME`**: `$HOME` is `/data/home` since 2026-12-24 (with a data partition; Neovim not tried with it), `$VIMRUNTIME` isn't set. When this was checked neither was: without `$HOME` Neovim's state directories (swap files, the log, shada) land in QOS's root, which can't nest directories: swap files fail (`-n` or `noswapfile`), the log goes to `nvim.log`.
- **Jobs and the shell** (`:!`, `jobstart`, `system()`): libuv uses `fork` and `exec` (libposix's `execve` is `ENOSYS`) and `socketpair` for the pipes (refused then, `AF_UNIX` works now); `posix_spawn` works now, libuv's `qos` platform would have to use it.
- **LuaJIT** (needs `mmap` with `PROT_EXEC`), the tree-sitter parsers (shared libraries: `nvim_bin` doesn't build them), `:help` tags.
- The port as a `./ports.sh` recipe: the steps above are by hand.
