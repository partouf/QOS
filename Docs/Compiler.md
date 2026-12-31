# A compiler on QOS: clang and ld.lld

clang and ld.lld from LLVM with the QOS target (`/opt/git/llvm-project`, branch `qos-target`), cross-built as 64-bit QOS programs with QOS's own compiler (`x86_64-qos-g++`), run on QOS from the FAT32 data partition: `clang hello.c -o hello` on QOS makes a QOS program that runs there. The recipe is `ports/llvm/` (`build.sh`, `sysroot.sh`, the patches and headers there, each with its reason).

## Building

```
ports/llvm/build.sh source      # the commit's llvm, clang, lld, cmake, third-party, libc into
                                # Output/ports/llvm-src (git archive: the checkout is only read),
                                # ports/llvm/*.patch applied there
ports/llvm/build.sh configure   # CMake in Output/ports/llvm-qos
ports/llvm/build.sh build       # ninja clang lld llvm-ar llvm-cxxfilt llvm-objdump (long: in the background)
ports/llvm/build.sh sysroot     # the package clang, staged: Output/ports/pkg/ports-stage/clang
```

The build needs the 64-bit programs' libraries (`QOS_64=1`: `Output/x86_64`, libposix, the runtime, picolibc, the port `libstdcxx`) and, from the build machine, `llvm-tblgen` and `clang-tblgen` of the same commit (`HOST_TOOLS=`, default the checkout's `build-qos/bin`).

The configure line, in `build.sh`'s `configure`, in short:

- **QOS's CMake toolchain** (`cmake/qos-toolchain.cmake`, `QOS_ARCH=x86_64`, `QOS_OUTPUT=Output/x86_64`) and `-DUNIX=1`: QOS's CMake platform (`cmake/Platform/QOS.cmake`) doesn't set `UNIX`, and LLVM needs it for `LLVM_ON_UNIX` (its `Support/Unix` layer).
- **`-fno-lto`**: QOS's compilers optimise at the link by default; for LLVM that link would be enormous. `-O2` instead of QOS's `-Os`.
- **Minimal**: `LLVM_TARGETS_TO_BUILD=X86`, `LLVM_ENABLE_PROJECTS="clang;lld"`, host and default triple `x86_64-pc-qos`; static (`BUILD_SHARED_LIBS=OFF`, `LLVM_ENABLE_PIC=OFF`, no dylib, no plugins); `LLVM_ENABLE_THREADS=OFF`; zlib, zstd, libxml2, libedit, libpfm, ffi, curl, httplib, the on-disk CAS, telemetry, backtraces off; no tests, examples, benchmarks, docs, utils or extra tools; `CLANG_ENABLE_CIR=OFF` (it would want `mlir-tblgen`), no static analyzer, no Objective-C rewriter; no exceptions, RTTI or unwind tables.
- **Linked with** `libstdcxx_threads.o -lstdc++ -lpthread` (`CMAKE_CXX_STANDARD_LIBRARIES`, below).
- **Checks that only compile**: QOS's toolchain file links nothing in CMake's checks, so a function a header declares counts as there. Those QOS declares but hasn't, or has without what LLVM uses with it, are given: `HAVE_GETAUXVAL=0` (no `AT_PAGESZ`: `getpagesize` instead), `HAVE_FUTIMES=0`, `HAVE__UNWIND_BACKTRACE=0`, `HAVE_REGISTER_FRAME=0`, `HAVE_DEREGISTER_FRAME=0`, `HAVE_UNW_ADD_DYNAMIC_FDE=0`.

### What QOS as a host needed

**LLVM** (`ports/llvm/qos-host.patch`, on the copy; each a `__QOS__` beside an existing platform's case):

| Where | Why |
|---|---|
| `Support/Unix/Path.inc`, `getMainExecutable` | the program's own path through `/proc/self/exe`, as on Linux (libposix mounts it). The generic way, `dladdr`, gives QOS's path from the root without its `/` (`data/bin/clang`), which `realpath` reads as relative to the working directory: clang wouldn't find its headers or `ld.lld` |
| `Support/Unix/Path.inc`, `getprogpath` | the fallback through `argv[0]` and `$PATH`, compiled for QOS too |
| `Support/Unix/Path.inc`, `statvfs` | picolibc's `struct statvfs` has POSIX's `f_flag`; every QOS file system counts as local (`is_local`) |
| `Support/Unix/Program.inc`, `wait4` | no `wait4`: `waitpid`, without the child's resource usage |
| `Support/Unix/Program.inc`, `commandLineFitsWithinSystemLimits` | QOS starts a program with at most 64 arguments (`qos::arguments::MAX_COUNT`, the name included) of at most 3072 bytes (`run::MAX_ARGUMENTS`): a longer command line goes into a response file (`@file`). clang runs cc1 in a process of its own whenever there is more than one job (compile and link), and cc1's line has about 70 arguments |
| `Support/Unix/Unix.h` | no `ru_maxrss` in picolibc's `struct rusage` |
| `Support/ExitCodes.h` | no `<sysexits.h>`: `EX_IOERR`'s usual value, as on Windows |

**Stand-ins** (`ports/llvm/qos_stand_ins.cpp`, linked into both): POSIX functions libposix doesn't have, each only as far as LLVM needs it, so none belongs in libposix as it is: `alarm` (QOS sends no signals: never raised, so a timeout of `ExecuteAndWait` isn't enforced; clang's driver uses none), `getsid` (every process alive: a stale module-cache lock file is waited out, never taken over), `mprotect` (accepted, not enforced, as libposix's `mmap` documents; only LLVM's JIT uses it), `posix_madvise` (advice, ignored).

**libstdc++ with threads** (`ports/llvm/include/bits/`, ahead of QOS's own): QOS's programs have libstdc++ without threads (`Src/user/runtime/include/bits/c++config.h`), so without `std::mutex`; LLVM names `std::mutex`, `std::recursive_mutex`, `std::shared_mutex`, `std::condition_variable` and `std::call_once` even when built without threads. Here they are libstdc++'s POSIX ones on libpthread (without glibc's clock variants, which libposix doesn't have), called directly rather than through weak references (otherwise `std::call_once` fails in a static program). Linux's futex is off too (`std::future` waits on a condition). What libstdc++.a would hold for them (QOS's is built without threads) is in `ports/llvm/libstdcxx_support.cpp`: `std::condition_variable`'s members, what `std::call_once` uses without thread-local storage, `std::thread` on libpthread (lld's other flavours and clang's driver name it; nothing starts one here), `std::future`'s result base, `__basic_file`'s constructor (its argument is the lock type, which threads change), the aligned `operator new`/`delete` and `std::set_new_handler`. Also linked: libgcc_eh (libstdc++'s `exception_ptr` names the unwinder; never called).

**Sizes:** `clang` 119MB as linked (101MB stripped, loaded from `0x400000` to about `0x6480000`, well below the heap at `0x10000000`), `lld` 69MB (59MB stripped); the tree for `/data` is about 300MB, so a test disk needs a bigger data partition (`DATA_MB=1024`, below). The first build takes about 40 minutes on 10 jobs; a change to the headers in `ports/llvm/include` builds everything again.

## The package clang

`sudo pkg install clang` puts it in `/data/pkg/clang` (82MB to download, 206MB installed). `ports/llvm/sysroot.sh` stages it; its configuration names files from its own place (`<CFGDIR>`), so the tree works in any directory:

| Path | What |
|---|---|
| `bin/clang`, `bin/ld.lld`, `bin/ar`, `bin/c++filt`, `bin/llvm-objdump` | the programs, stripped (`llvm-ar`, `llvm-cxxfilt`) |
| `bin/clang++` | a small program (`ports/llvm/launcher.cpp`) that starts `clang` in its C++ mode: a program started through a link has the name of the file behind it, so a link doesn't do, and a copy is another 100MB. Not a script: `make` starts it itself. `bin/ranlib` is the same for `ar s` |
| `bin/x86_64-pc-qos-clang.cfg`, `bin/x86_64-pc-qos-clang++.cfg` | the driver's default configuration, read from the program's directory: `--sysroot=<CFGDIR>/../qos`, `-fuse-ld=lld`, QOS's include directories, its usual code flags; for C++ gcc's libstdc++ headers, `-nostdlib++`, `-fno-exceptions -fno-rtti -std=c++26` (as `tools/make_toolchain.sh`'s clang configuration for the build machine) |
| `lib/clang/N/include` | clang's own headers (`stddef.h`, `stdarg.h`, the intrinsics), found as `../lib/clang/N` from the program |
| `qos/usr/include` | picolibc's headers (not the ports': their libraries aren't in the package) |
| `qos/include/{runtime,posix,picolibc,gnu,libstdc++,cpp,fmt}` | QOS's include directories, in the order its compilers search them |
| `qos/c++/V` | gcc's libstdc++ headers (without the 32-bit ones) |
| `qos/usr/lib/libc.so` | QOS's C library, a linker script as `tools/make_toolchain.sh`'s, its paths in the sysroot (lld looks for an absolute path of a script in the sysroot there first): `usr/lib/qos/` libqosrt, libposix, libssp_nonshared, picolibc's libc, and the modules' import libraries as needed |
| `qos/usr/lib` | (all archives without debug information: gcc's is compressed with zlib, which this lld lacks) also `user.ld` (the programs' linker script: the driver passes it), `libgcc.a`, `libpthread.a`, `libm.a`, `libstdc++.a` (and the `_eh` ones), every module's import library (`-lmodules`, ...) |
| `qos/usr/lib/imports` | the import libraries under their sonames (`fs`, `channels`), for `-rpath-link` |

## Using it

`data/bin` is in `$PATH`:

```
cd /data/work
clang hello.c -o hello && ./hello              # C: compile and link (ld.lld started by the driver)
clang -c hello.c && ld.lld --version            # the steps one by one
clang++ -O2 hello.cpp -lstdc++ -o hello         # C++ with <print> or <iostream>: libstdc++ by name
```

Tested in QEMU (64-bit, `-m 4096`, the disk on AHCI): `clang --version`, `clang -c`, `clang hello.o -o hello`, `clang -O2 hello.c -o hello` in one step, `clang++` with `std::println` and with `std::cout` (`-lstdc++`), `clang -g`; each program ran and printed what it should. Times as seen from `probed` (start to end, so with its polling): `clang -c hello.c` 0.8 s, `clang -O2 hello.c -o hello` (cc1 and ld.lld each a program of their own) 1.7 s, `clang++ -O2` of a `std::println` program (`<format>` is big) 10 s. Memory: cc1 for that C++ program had 182MB at its peak (the 100MB image included), the driver 97MB.

**On IDE, loading is slow:** with the disk on IDE (`./run.sh` without `--ahci`) starting clang took 15 s and ld.lld 10 s, reading the 100MB file; on AHCI (DMA) the same is well under a second.

As a package (2026-12-31, linked again with that day's libposix, on an installed QOS of the day before with `/data`
on ext4, from the mock server): installed in 8 to 11 s, `pkg verify` finds it intact, `clang`, `clang++` with
`std::println` (9 s), a project of two files with `make` (`CXX = clang++`), the same through a static library (`ar`, `ranlib`), 64 arguments, removed again; `e2fsck`
finds nothing afterwards.

The programs must match the QOS they run on: clang and lld are linked with the current libposix, whose imports (`fs`'s exports) the QOS volume's modules must have (`an import is missing` otherwise: make the disk's QOS part again from a current `qos64.img`).

## Limits

- **Temporary files go into the working directory** (`hello-1a2b3c.o`, `response-....txt`, removed afterwards): `TMPDIR` is unset and picolibc's `P_tmpdir` is empty. `/tmp` would not do: it is each program's own (`Docs/FsLayers.md`), so ld.lld wouldn't see the object clang wrote there. `TMPDIR` set to a directory on a disk works as well. The working directory must be writable (`/data/...`).
- **No threads:** LLVM is built without them (`LLVM_ENABLE_THREADS=OFF`); lld links on one thread.
- **cc1 runs as a program of its own** for compile-and-link (another 100MB load; on AHCI cheap), through a response file (above).
- **No zlib or zstd:** no compressed debug sections, in or out.
- **Only 64-bit QOS programs** as set up: the configuration file is chosen by the target, so `--target=i686-pc-qos` finds no sysroot (no `stdio.h`); 32-bit would need its own sysroot and `i686-pc-qos-clang.cfg`.
- **C++ without exceptions or RTTI** by default, as QOS's other compilers (the config file); `-lstdc++` for what needs the library (iostream, `<print>`'s locale and floating point).
- Not tried yet: ld.lld's other flavours, a large project.
- **64 arguments** at most for a program on QOS: `make` can't start a compiler with more (`Arg list too long`); a file with them can (`@file`).
