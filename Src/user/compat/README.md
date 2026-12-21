# Src/user/compat: not QOS

Nothing in this directory is QOS's interface. It is here only because
existing software (Lua, curl, Neovim, Zig's `std`, the ports in `ports/`)
won't build without the C, POSIX and GNU interfaces it was written
against. It is the price of running that software, not a design: QOS's own
interfaces are C++ (`qos/runtime/`, `qos/modules/`, `<filesystem>` in
`Src/user/runtime/include`).

- Don't use any of it in new QOS code. A QOS program uses the runtime and
  the modules, not `open`, `socket` or `pthread_*`. The exceptions are the
  tests of this layer (`socktest`, `stdiotest`, ...).
- Add to it only when a port needs it, as little as that port needs, and
  say which port in the header's comment. Values and layouts are Linux's,
  so ported code builds without changes.
- Modules never see it (`QOS_MODULE_FLAGS`, `tools/cxxflags.sh`): they
  aren't linked with libposix.

| Directory | What | Implemented by |
|---|---|---|
| `posix/` | libposix (`Output/libposix.a`): the POSIX calls picolibc is built on, and the C library's missing parts (files, sockets, names, picolibc's locks and `errno` per thread, the thread table they use, ...) | its `.cpp` files, on the runtime and the modules |
| `pthread/` | libpthread (`Output/libpthread.a`): POSIX threads and semaphores on QKernel's module `threads`, a library of its own: only programs that start threads link it (`-lpthread`, `-pthread`, CMake's `Threads::Threads`) | `pthread.cpp`, on libposix's `thread_records` and `waiting` |
| `posix/include/` | headers for what libposix adds: `<sys/socket.h>`, `<netinet/*.h>`, `<arpa/inet.h>`, `<netdb.h>`, `<net/if.h>`, `<sys/un.h>`, `<sys/uio.h>`, `<sys/utsname.h>`, `<sys/resource.h>` (`prlimit`), `<pthread.h>` and `<semaphore.h>` (implemented by `pthread/`) | `posix/`, `pthread/` |
| `picolibc/include/` | fixes over picolibc's own headers (each `#include_next`s picolibc's): C linkage (`<poll.h>`, `<sched.h>`), what it lacks (`<unistd.h>`, `<limits.h>`, `<setjmp.h>`, `<sys/ioctl.h>`) | nothing, or `posix/` |
| `gnu/include/` | glibc's dynamic-linking interface and its device numbers: `<elf.h>`, `<link.h>`, `<dlfcn.h>` (for libgcc's unwinder and cpptrace); `<sys/sysmacros.h>` (`makedev`, `major`, `minor`: macros, for libarchive) | `Src/user/runtime/dladdr.cpp`, `dl_iterate_phdr.cpp` |

Programs' compilers search `Src/user/runtime/include`, then `posix/include`,
`picolibc/include`, `gnu/include`, then libstdc++'s and picolibc's headers
(`tools/make_toolchain.sh`).
