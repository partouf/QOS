# The C library and the runtime as shared libraries

A plan (2026-12-31), nothing of it is built. Today every program contains its own copy of `libposix`, `libqosrt`, picolibc, `libpthread`, {fmt}, parts of libstdc++ and libgcc. This plan makes them libraries that are loaded, so that a change in one of them means replacing one file instead of linking every program again (clang and lld included).

How shared libraries work now: `Docs/SharedLibraries.md`. Everything here is for the 64-bit image. What is measured and what isn't is said with the numbers; choices that are the user's are under "Open choices", with their options.

## In short

- One library, `lib/libc.so.1`: picolibc (with libm), `libposix`, `libqosrt`, `libpthread` and {fmt}. A program keeps a small start file and its own code.
- The first version needs **no change in QKernel**: its loader already does what such a library needs. A trial link of the existing objects gives a library of 0.7 to 0.9MB and programs that are 23% to 37% smaller together.
- QKernel changes come later, each for one thing: a library replaced while programs use it, thread-local variables in libraries, exceptions across libraries, sharing relocated pages.
- The ports' libraries keep working during the change: they leave the C library undefined, and it doesn't matter to them whether the program or `libc.so.1` has it.
- Static linking stays possible (`-static`), and stays in use for `bin/linux` and for the programs that repair a system without a working `lib/`.

## What is linked statically now, and why

| Archive | From | Why static |
|---|---|---|
| `libqosrt.a` | `Src/user/runtime`, `Src/cpp/interfaces`: the start code, streams, `new`, thread storage, the callers' side of the modules | grew out of the start code; uses symbols of the program's linker script |
| `libposix.a` | `Src/user/compat/posix` | on top of the runtime |
| `libc.a` | picolibc, libm inside it (`libm.a` is an empty stub) | "the C library is the program's": one heap, one `errno` |
| `libpthread.a` | `Src/user/compat/pthread` | as `libposix` |
| {fmt} | `third_party/fmt`, headers only (`FMT_HEADER_ONLY`) | compiled into each program |
| `libstdc++.a`, `libstdc++_eh.a`, `libgcc_eh.a` | the port `libstdcxx`; the first without exceptions, the others for programs that use them | built `--disable-shared` |
| `libgcc.a`, `libssp_nonshared.a` | GCC, `tools/make_toolchain.sh` | static on every system |
| ports: `ssh`, `lzma`, `zstd`, `solv`, `lua`, `smb2`, `ftxui`, `expat`, `freetype`, `png16`, `pcre2`, `brotli`, `cpptrace`, ... | `ports/` | nobody asked for shared ones yet; `z`, `ssl`, `crypto` and `curl` are |

The compiler's `-lc` is a linker script (`Output/x86_64/toolchain/lib/libc.so`) that names the archives. When a program links a shared library, `tools/qos-driver.sh` pulls what that library uses from the C library into the program (`-u NAME`) and exports it. So a library that starts to use one more C function needs every program that uses it linked again.

The archives are compiled for a fixed address, but position-independent ones exist too, for `bin/linux`: `libposix_pic.a`, `libqosrt_pic.a`, `libpthread_pic.a` and `picolibc-pic-build/libc.a` (`build_pic_libraries`). The new library is made of those.

## Measurements

From the files in `Output/x86_64` of 2026-12-31, by symbol name; link-time optimisation moves code between functions, so the split is approximate, the totals are exact.

**What is in the programs.** 53 programs in `bin` and `sbin` are 7,241,200 bytes on the image (with symbol names). Together they load 4,810,061 bytes into memory:

| Part | Bytes |
|---|---|
| their own code (with what couldn't be attributed by name, such as all of `curl`'s port) | 1,468,638 |
| {fmt} | 604,036 |
| `libposix` | 553,602 |
| picolibc | 452,188 |
| `libqosrt` | 135,334 |
| `libpthread` | 4,306 |
| libstdc++ (almost all of it in `ftasklist`) | 172,646 |
| templates of the C++ headers | 66,836 |
| ports: solv 268,874, ssh 125,438, lzma 59,139, lua 47,826, smb2 35,661, zstd 28,679, others | 583,510 |
| without a symbol: texts, symbol tables, alignment | 768,965 |

`kill` loads 19,945 bytes, of which 1,234 are its own.

**clang and lld** load 101,012,962 and 58,664,771 bytes. The C library's part is 0.3% (296KB and 214KB), libstdc++ 0.2MB each. What they really have twice is LLVM: of lld's 56.5MB of named code and data, 48.6MB has a name that clang has too.

**A trial.** The position-independent archives linked into one library, and 51 programs linked against it (all but `linux`, which stays static, and `curl`, which its port builds). These files were linked and measured, not run. In bytes:

| | today | C library shared | {fmt} in it too |
|---|---|---|---|
| 51 programs, as on the image | 6,453,248 | 4,954,552 | 4,062,872 |
| 51 programs, stripped | 4,777,584 | 3,776,728 | 3,158,056 |
| the library, as on the image | | 850,096 | 920,088 |
| the library, stripped | | 654,568 | 699,624 |
| **saved on the image, library counted** | | **648,600** | **1,470,288** |
| **saved, all stripped** | | **346,288** | **919,904** |

Some of them, stripped: `kill` 29,984 → 12,912, `ls` 79,232 → 36,000, `netdiag` 100,944 → 24,856, `sshd` 352,424 → 252,768, `pkg` 1,082,144 → 905,008.

**Three things the trial showed**, which decide whether it helps at all:

1. **Export only what is meant to be used.** With every symbol exported, programs got *larger*: the library's own copies of C++ templates have the same names as the program's, which the linker then keeps and exports. With a list of exports this is gone.
2. **`qos-driver.sh` must not add its `-u` names** for this library: each one landed in every program's symbol table (some 8KB in `kill`).
3. **{fmt} has to be compiled as a library** (no `FMT_HEADER_ONLY`, `FMT_BUILTIN_TYPES` on). It is the largest part of most small programs: without it `kill` loads 17,008 bytes, with it 5,678.

**Starting a program.** The work of QKernel's linker, copied to a small program on the build machine (its processor, everything in the cache; QOS itself not measured):

| | relocations by name | relative | time |
|---|---|---|---|
| `kill` now | 7 | 0 | 1 µs |
| `kill` with the library | 139 | 870 | 31 µs |
| `sshd` with the library, `libcrypto.so`, `libz.so` | 551 | 26,190 | 176 µs |
| the same, library linked without `-Bsymbolic` and an export list | 1,758 | 26,055 | 409 µs |

Mapping and copying the library's writable pages comes on top; against it stands that less is read from the disk.

**Memory.** Today nothing of two different programs is shared, nor of two runs of one program. The library's code and constants (about 0.7MB) would be in memory once. Its writable pages are per program: 14KB of data, of which 13KB is read-only after relocation, and 35KB of zeros, 13 pages together. A small program like `kill` has 10 pages of its own now, and would have 3 and the library's 13. So small programs use *more* private memory until that is reduced ("Writable memory", below); larger ones use less.

**Room.** The QOS volume may be 32MB (65,535 sectors); the image is 17,277,440 bytes. File names there have at most 12 characters: `libc.so.1` fits, `libstdc++.so.6` doesn't. The library area, `0xD0000000`..`0xDF700000`, is 247MB for everything in use at once, of which up to 64MB may go to the random start. The C library takes 0.7MB of it; one with LLVM's shared 48.6MB fits too, two versions of that as well.

## The design

### One library

`lib/libc.so.1` holds picolibc, `libposix`, `libqosrt`'s shared part, `libpthread` and {fmt}. They already depend on each other in both directions (picolibc's locks and `errno` are in `libposix`, `libposix` uses the runtime's streams, both use picolibc), so one file avoids several that only work in matching versions. `-lpthread` and `-lm` stay valid as empty archives. The weak references that ask "is `libpthread` linked?" are then always answered yes; it is 4KB.

Linked with:

- `-soname=libc.so.1`, `--hash-style=sysv`, `-z now`, `-z relro`, `-z separate-code`, as other libraries;
- `-Wl,-Bsymbolic-functions` and an **export list**, both made by the build (see "An interface that lasts");
- link-time optimisation inside the library, which stays.

### What stays in the program

A start file, `crt1.o`. `crt0.cpp` now does two jobs; they are split:

- **In the program:** `_start`, which passes a description to the library: `main`, the bounds of `.preinit_array` and `.init_array`, the template of the thread-local variables (`__tdata_start`, ...), the bounds of the code and the unwind tables; and `__dso_handle`. All of these are symbols of `user.ld`, different in each program, and the library can't refer to them.
- **In the library:** `qos::runtime::start(block, description)`: the main thread's block, the stack protector, the environment, the constructors, `main`, `exit`, and `arguments()`, `parent()`, `become_copy_of()` and so on.

`thread_storage.cpp`, `dl_iterate_phdr.cpp` and `dladdr.cpp`, which also use `user.ld`'s symbols, read them from the kept description. The description begins with its own size, so that a later version can add to it and still start older programs.

`libgcc.a` (a few arithmetic helpers) and `libssp_nonshared.a` stay static, as everywhere: they are tiny and must be hidden in each file.

### Data of its own per program

This needs nothing new. QKernel copies a library's writable pages for each program, so the heap's state, stdio's buffers, the environment and the list of `atexit` functions are the program's own, as now. The heap itself is QKernel's (`grow_heap`), one per program. As there is exactly one `libc.so.1` in a program, there is one heap and one `errno`, for the other libraries too.

The trap is a program that has **two** C libraries: a static one, and `libc.so.1` through a library that names it. Memory allocated by one and freed by the other breaks the heap. So **a library doesn't name the C library** in its `DT_NEEDED`, as now; only the program does. Then every library works with both kinds of program, and the ports' libraries needn't be rebuilt at the same moment. The driver checks it: a library with `libc.so.1` in its `DT_NEEDED` is refused at the link.

### Thread-local variables

In the trial library there are two: `errno` and libpthread's pointer to the current thread. QKernel refuses a library with a `PT_TLS`.

- **First:** these two move into a small fixed record at the thread pointer, in front of which the program's own thread-local variables stay where the linker expects them. `errno` is already a function call (`__qos_errno`), so programs notice nothing. The library then has no `PT_TLS`.
- **Later, for every library** (libstdc++ with threads, LLVM): QKernel accepts a `PT_TLS` and gives each library a fixed place below the thread pointer. That is possible because all libraries are known before the program starts (there is no `dlopen`). It fills in three more relocations: `R_X86_64_TPOFF64` (the variable's offset), and `DTPMOD64`/`DTPOFF64`, for which `__tls_get_addr` in the library only adds the two. `arguments::Library` tells the runtime where the templates are; it copies them into each thread's block, as it does the program's.
- **Emulated TLS** (what clang makes by default for `i686-pc-qos`): `emutls.cpp` moves into the library as it is; one index for all objects of the program.

### Constructors and the end

The library's constructors run from its own `start`, in the order QKernel lists the libraries (each after those it needs). Since the other libraries don't name `libc.so.1`, that order doesn't say it comes first; `start` therefore sets up everything they may use (streams, environment, locks) before it runs any of them. The parts of the C library that have constructors must be found and moved there, or its init array run first by name. The end is as now: `atexit`, the program's destructors, the libraries' in reverse, `_exit`.

### fork, copies, spawn

`COPY_PROGRAM` copies the writable pages, shares those marked `SHARED` and counts one more user of each library (`linker::retain`). Copies already work this way in programs with `libcurl.so`. A copy keeps the version its original had. `posix_spawn` starts a program anew and has nothing to do with it.

### Variables and functions with one address

Programs are not position-independent, so a program that uses a variable of a library gets a copy of it (`R_X86_64_COPY`), and the library must use that copy. In the trial there are two: `environ` and `__stack_chk_guard`. With `-Bsymbolic` the library would go on using its own. So:

- `-Bsymbolic-functions`: calls within the library are bound when it is linked, variables by name when it is loaded. The trial used the full `-Bsymbolic`; the number of names to look up will lie a little above its 139.
- Later, `-mno-direct-extern-access` for programs (GCC 12 and newer): they then reach a library's variables through their address table and there are no copies. It also makes a function's address the same in program and library, which `-Bsymbolic-functions` doesn't promise.

A program may replace `operator new` and `delete`: the C++ standard says so. Those are left out of the binding (`--dynamic-list-cpp-new`). Whether a program may also replace `malloc` for the library's own use is an open choice.

### C++ exceptions across libraries

Now `dl_iterate_phdr` reports only the program, so an exception that passes through a library ends the program. To do:

1. `arguments::Library` also gets the library's base address. A library's first page has its ELF headers, so the runtime finds its unwind tables from that, and `dl_iterate_phdr` and `dladdr` report every library. Their structures become the 64-bit ones: `<link.h>` has `Elf32_Phdr`, which doesn't match a library's real headers.
2. One unwinder per program: `libgcc_eh` goes into the shared libstdc++, whose two builds become one, with exceptions and RTTI. Programs built without exceptions can use it: something thrown into them ends in `std::terminate`, with the message.
3. It is built with threads. Now the record of the exception being handled is one variable for all threads (`__cxa_get_globals`), so two threads that throw at the same time disturb each other. This is a fault today, for any program with threads that uses the port's `libstdc++_eh.a`.

### Looking up names

What a start costs is above. In order of effect: the export list and binding within the library (1,758 → 551 names for `sshd`); in QKernel, computing a name's hash once per name instead of once per object searched (`Link::find`; a third less time in the trial); then sharing relocated pages (next). Binding at the first call would save little, and would need a writable address table: it stays `-z now`.

### Writable memory

- picolibc's `atexit` list (10KB) and `fcvt` buffer (5KB) are most of the library's zeros: allocated on first use, small programs save up to 4 pages.
- **Relocated once for all programs** (a change in QKernel, open choice): a library is at the same address in every program that uses it, so the pages that hold only its own addresses are the same everywhere. QKernel could relocate them once in the snapshot and map them shared and read-only. For `libcrypto.so` that is 25,295 relocations and up to 512KB in every program that uses it (`pkg`, `curl`, `sshd`, `sudo`, `sudod`, `sudokey`, `hashsum`), for `libc.so.1` up to 3 pages.

### Modules the library uses

The library calls 10 modules, `netsockets`, `netstack` and `netdev` among them. Today `echo` starts without a network module. If the library simply names them, **no program starts** when one isn't loaded: "unresolved import". Solution: the calls to modules a small program doesn't need are weak, as in programs that work without a module (`cmake/OptionalModules.cmake`); QKernel makes such an import 0, and `libposix` checks once and answers `ENOSYS` or `EAFNOSUPPORT`. `channels`, `fs`, `userenv`, `threads` and `memory` stay required, as in programs now. The alternatives are under "Open choices".

The import libraries move with the callers: a program names only the modules it calls itself. Of `kill`'s 6, one remained in the trial (`userenv`). The interface functions of `Src/cpp/interfaces` (`fs::mount_point` with typed arguments) are part of what the library exports.

### Signatures

Nothing changes in QKernel. `libc.so.1` is signed as every library in `lib/`; a program of clearance 0 to 2, or one allowed to make code at run time, loads only signed libraries, and this is one. But the library becomes part of *every* privileged program. The search looks in the program's own directory first, so an ordinary program in a directory a user can write may get another `libc.so.1` from there; that is no more than being able to replace the program. For privileged programs the signature stops it on a release image; on a development image QKernel only warns, as now.

### What stays static

| What | Why |
|---|---|
| `crt1.o`, `libgcc.a`, `libssp_nonshared.a` | belong to one file each; tiny |
| `bin/linux` | it lies at `0x7F0000000000` to leave the low addresses to the Linux program; libraries lie at `0xD0000000`, in the middle of those |
| `sbin/update` | it replaces the libraries: it must run when `lib/libc.so.1` doesn't |
| a shell and a way to copy a file (open choice which) | to repair a system by hand |
| the installer | it runs before there is an installed `lib/` (it could use the CD's; there's little to gain) |

QKernel, stage 2 and the modules don't use any of this. The archives go on being built, so `-static` gives anyone today's kind of program.

### Ports

Sharing pays only where several programs use much of a library. Measured, for the image:

| Library | whole | in the image's programs now | shared, on the image |
|---|---|---|---|
| `libssh` | 344KB | 125KB in 4 (`sshd`, `sudo`, `sudod`, `sudokey`) | 219KB larger |
| `liblzma`, `libzstd` | 149KB, 127KB | 59KB, 29KB, only in `pkg` | 189KB larger |
| `libsolv`, `libsmb2` | 607KB, 192KB | 269KB, 36KB, one program each | larger |
| libstdc++ (without exceptions) | 889KB | 173KB, nearly all in `ftasklist` | some 700KB larger |
| LLVM | | 48.6MB both in clang and lld | up to 48MB smaller, on `/data` |

So size isn't a reason for these, except LLVM; a fix that reaches every program by replacing one file is (libssh is a security library). Which of them become shared is an open choice. Shared ones that only packages use go to `/data`, as packages of their own, where names may be long.

LLVM has this built in: `LLVM_LINK_LLVM_DYLIB` and `CLANG_LINK_CLANG_DYLIB`. Whether its CMake files accept QOS for that, and how many relocations such a library has, isn't checked.

### Third parties and clang on QOS

The sysroot of the clang package gets `crt1.o`, a `libc.so` that links `libc.so.1`, and the archives for `-static`. Programs made there become smaller, and get fixes with the system. The package is linked against `libc.so.1` itself, so after that once, a change in `libposix` no longer needs clang and lld linked again.

### An interface that lasts

With a static library an old program always keeps what it was linked with. With a shared one, a new library has to go on serving old programs:

- **The number in the name** (`libc.so.1`) changes only when old programs would break. Both versions can then be in `lib/` side by side; a program loads the one it names.
- **Within one number things are only added.** The build compares the library's exports with a stored list (made by a script from the library, committed) and stops when one is gone or changed size. Types can be compared too, with `abidiff` (libabigail) on the debug information; not tried.
- **A structure that must grow** (`struct stat`, `dirent`, `pthread_mutex_t`): the changed function gets a new name in the library, chosen by the header (`__asm__("stat_2")`), and the old name goes on doing the old thing. That is symbol versioning without the loader knowing of it. Before the first release, structures that will grow get some spare room.
- **A program newer than the library** is refused at the start with the missing name ("unresolved import NAME"), as now; `pkg` prevents it with a minimum version.
- **C++ is the difficult part.** `qos::runtime` passes C++ types (`std::string_view`, `std::expected`, streams with virtual functions), and picolibc and `libposix` are plain C. A promise for C is much easier to keep than one for C++. How far the promise goes is an open choice.

### Packages and updates

`libc.so.1` is a system file (`lib/libc.so.1`) in a package of its own. `pkg_publish.py` already derives the rest: a package that has `libNAME.so` provides it, a program that names it needs it with at least the version it was built with, and the module exports a library uses become needs as well. So `pkg` installs the library before the programs that need it, and holds a library back whose exports the running system lacks.

**An update while programs run.** This needs a change in QKernel. A library's place is known by its path, and as long as one program uses it, new programs get the old copy. With `libcurl.so` that lasts a moment; `libc.so.1` is always in use (`sshd`, `g19d`, `wayland`), so a new one would never be used before a restart, and a new program that needs a new function would be refused though the right file is there. Solution: a place is known by its path *and which file it was*. At each load QKernel looks whether the file is still the same; if not, the old place loses its name and stays for its users, and the new file gets a place of its own. How it tells them apart is an open choice.

**Half an update.** One file is replaced whole: `update` writes `etc/update.new`, reads it back and renames it. Between files the order protects: the library first, since it only adds; then the programs. Power lost in between leaves old programs with a new library, which works. For a new number: the new library, then the programs, and the old library goes when no installed package needs it.

**A library that is broken** although it is signed and complete would stop every program. Before the rename `update` starts a small test program with the new file (from a directory of its own, where the search finds it first): it allocates, prints, opens a file and starts a thread. Only when that ends with 0 is the file put in place, and the previous one is kept as `lib/libc.prev`. If the system still doesn't come up, the static `update` puts that back; from where it is started then (`mods/startup` when the first program fails, or by hand from the static shell) belongs to the choice of rescue programs.

## Steps

Each step works by itself, and its tests are added to those that exist (`cctest`, the thread, fork and socket tests of `tools/make_test_disk.sh`). All in QEMU, 64-bit.

1. **The library and one program.** `crt1.o` split off, the two thread-local variables moved, the export list, `libc.so.1` built from the position-independent archives, a switch in the driver. Only on the test disk, where the search finds it next to the program. *Tests:* a program that uses the heap, stdio, `errno` in two threads, `fork`, `atexit`, constructors and `environ`; the same program linked statically gives the same output; `readelf` shows no TLS and only expected imports. *Gain:* none in size yet; it shows whether the trial holds when it runs.
2. **{fmt} compiled once**, inside the library. *Tests:* the output of every kind of format compared with today's, floating point too.
3. **The image's programs**, all but the static ones, with the weak module calls. *Tests:* boot, every program started once, start with the network modules left out, `libcurl.so` and `libcrypto.so` with a program of each kind; the time to start `echo` 100 times before and after; frames in use after the boot before and after. *Gain:* about 1.47MB on the image, less what the static rescue programs keep (`update` 59KB, `sh` 44KB); a change in `libposix` or the runtime means building and replacing one file instead of 51.
4. **Updating it:** places known by file, the package, `update`'s test and the way back, the check of the interface in the build. *Tests:* replace the library while `sshd` runs and start a program that needs a function only the new one has; cut the power between library and programs (stop QEMU); install a library that fails its test. *Gain:* fixes reach every program through one package.
5. **The ports' programs and clang** (`curl`, `make`, `lua`, `tar`, `xz`, the compiler's sysroot). *Tests:* each port's own; compile and run a program on QOS, dynamic and static. *Gain:* 0.5MB in clang and lld together, 20 to 80KB in others (estimated from the trial); above all, no more linking LLVM again for a change in `libposix`.
6. **Faster starts and less memory:** the hash once per name, the buffers on first use, relocated pages shared if chosen. *Gain:* a third of the look-up time, up to 4 pages in each small program, up to 0.5MB of memory in each program with `libcrypto.so`.
7. **Thread-local variables in libraries and exceptions through them**, libstdc++ built once, shared, with threads. *Tests:* a throw from a library caught in the program and the reverse, two threads throwing at once, a library with `thread_local` objects and their destructors, in threads and after `fork`. *Gain:* on the image none (it would grow if libstdc++ went there); needed for step 8 and for other people's C++ libraries.
8. **LLVM as a shared library**, in its package. *Tests:* clang and lld compile and link QOS programs with the same result. *Gain:* up to 48MB of the 160MB they take on `/data`, and as much memory when both run.

## Open choices

| Choice | Options |
|---|---|
| **One library or several** | *One* (assumed above): no mismatched versions, one search. *C (`libc.so.1`) and QOS's C++ runtime (`libqos.so.1`) apart*: the C part can promise more and change less often; two files that must fit, and `libposix` uses the runtime, so its streams would have to move |
| **What is promised to old programs** | *C only:* C++ programs that use `qos::runtime` are rebuilt when its number changes. *C and C++:* everyone's programs last, and the runtime's classes can hardly change any more. *Nothing until a first release:* the number changes freely until then |
| **Modules that aren't loaded** | *Weak calls with a check* (above): each optional call needs one. *The sockets in a second library* that only network programs name: clean, but anything that uses `poll` on both files and sockets needs it. *QKernel binds a missing export to a stub* that ends the program or gives an error: nothing to do in the library, but an error at the start becomes one at run time, for every program |
| **How QKernel sees that a library was replaced** | *Its signature* (at the end of the file): exact, one small read per library and start; unsigned files need something else. *Size and time:* no read, but the QOS volume keeps no times. *`fs` tells QKernel* when a file is replaced: no cost at a start, a new tie between the two. *No change:* a restart after updating the library |
| **Relocated pages shared** | *Yes:* the savings of step 6; the loader has to tell which pages hold only the library's own addresses, and rules out different addresses per program for good. *No:* the loader stays simpler |
| **Where the C library is searched** | *As every library*, the program's directory first: a package may bring its own. *Always `lib/`:* one C library for all, one more rule in QKernel; step 1's test disk then needs another way |
| **Static programs for repairs** | `update` alone; with `sh`, `cp` and `mv`; or a separate directory with a few static tools |
| **Which ports become shared** | None but LLVM (smallest image); `libssh` for its security fixes (+219KB); all of them, those on `/data` as packages |
| **Replacing `malloc`** | *Not for the library's own calls:* faster, one name less to get wrong. *Allowed*, as on Linux: `malloc`, `free` and the like stay looked up by name |
| **The stack protector's value** | *A variable* as now: every protected function in a library reads its address first. *In the thread's record*, as Linux has it (`-mstack-protector-guard=tls`): no variable to share, a value per thread; everything is compiled again once |

## Not verified

- No program was run with the library; the trial only linked them. Its library also had duplicate definitions (picolibc's `getenv`, `system`, `wait` next to `libposix`'s), where the linker took the first, as intended but not checked one by one.
- Start times are of the build machine. The cost of a call through the address table and of the optimisation lost between program and library isn't measured.
- Whether all of picolibc, linked whole, behaves as the parts programs take from it now.
- LLVM's own settings for shared libraries on QOS, and `abidiff` on these files.
