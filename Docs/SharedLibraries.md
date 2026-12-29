# Shared libraries for programs

How a program in ring 3 uses shared libraries (`lib/*.so`, or next to the program, see "Where a library is found"): how they are built, how QKernel loads and links them when it loads the program, how one copy of their code is shared by every program that uses them, and how their constructors run. QKernel links but never runs a library's code: that is the program's own `_start`.

Code: `Src/cpp/kernel/loading/linker/` (the linker: `linker.cpp`, and in `detail/` the places every program shares, one link and its relocations, and the search for a library's file, `search.cpp`), `Src/libpaths` (`etc/libpaths`), `qos/kernel/linker.h`, `Src/cpp/kernel/programs/program.cpp`, `qos/kernel/program.h` (the loader that calls it), `qos/abi/arguments.h` (what the program is told), `Src/user/runtime/crt0.cpp` (the constructors), `cmake/qos-toolchain.cmake`, `cmake/Platform/QOS.cmake`, `tools/make_toolchain.sh`, `tools/qos-driver.sh` (the build). Summaries also in `Kernel.md` (Programs) and `Build.md` (programs with CMake, ports).

## Which libraries there are

| Library | From | Used by |
|---|---|---|
| `lib/libsyslog.so` | `Src/user/libraries/syslog/` (QOS's own, `LIBRARIES` in `tools/build_lib.sh`); imports the module `netsockets` | `bin/logger` |
| `lib/libz.so` | the port `zlib` (`./ports.sh zlib`) | `zexample`, `minigzip`, `libcurl.so`, `sshd`, `cctest` |
| `lib/libssl.so`, `lib/libcrypto.so` | the port `openssl` | `libcurl.so`, `hashsum`, `sshd`, `ssltest`, `cctest` |
| `lib/libcurl.so` | the port `curl` | `bin/curl`, `sbin/pkg` |

The C library (picolibc), `libposix`, the runtime (`libqosrt`) and libstdc++ are not shared libraries: every program links them statically (see "The C library is the program's").

## The picture

```mermaid
flowchart TD
    subgraph BUILD ["Build (host)"]
        LIBSRC["add_library(NAME SHARED ...)<br/>-fPIC, ld -shared<br/>sysv DT_HASH, -z now, -z relro, -z separate-code<br/>C library left undefined"]
        PROGSRC["add_executable + target_link_libraries(NAME PRIVATE lib)<br/>-fno-pic, user.ld at 0x400000<br/>qos-driver.sh: libc, libposix, libqosrt linked in,<br/>what the libraries use exported in .dynsym"]
        LIBSRC -->|"lib/NAME.so on the image"| IMG[("qos.img")]
        PROGSRC -->|"bin/NAME (DT_NEEDED libNAME.so)"| IMG
    end

    subgraph LOAD ["QKernel, BSP: program::load + linker::link"]
        L1["map the program's PT_LOADs<br/>parse its PT_DYNAMIC"]
        L2["each DT_NEEDED with '.so': searched for<br/>(own dir, program dir, ../lib, lib/, etc/libpaths)<br/>breadth first, each name and path once"]
        L3{"place of that path<br/>RESIDENT?"}
        L4["first user: read the file,<br/>give the path its address (for good),<br/>make the snapshot"]
        L5["map code + read-only pages SHARED<br/>copy writable pages from the templates"]
        L6["relocate: the libraries, then the program<br/>symbols: program → libraries → module exports"]
        L7["read-only after relocation (GOT, RELRO)<br/>Library entries at the top of the stack"]
        L1 --> L2 --> L3
        L3 -->|"no"| L4 --> L5
        L3 -->|"yes: users + 1"| L5
        L5 --> L6 --> L7
    end

    subgraph RUN ["The program, ring 3 (its AP)"]
        R1["_start(block): .preinit_array,<br/>each library's init array (dependencies first),<br/>the program's .init_array"]
        R2["main"]
        R3["exit: atexit, the program's destructors,<br/>the libraries' fini arrays, last library first"]
        R1 --> R2 --> R3
    end

    IMG --> L1
    L7 -->|"IRET"| R1
    R3 -->|"EXIT: linker::release<br/>last user frees the snapshot"| FREE(["place UNUSED again<br/>(its address stays)"])
```

## Building a library

A library is a CMake target: `add_library(NAME SHARED ...)` with the toolchain `cmake/qos-toolchain.cmake` (`CMAKE_SYSTEM_NAME QOS`, platform file `cmake/Platform/QOS.cmake`). For QOS's own libraries that is `Src/user/libraries/NAME/CMakeLists.txt`, in `LIBRARIES` in `tools/build_lib.sh`; `./build.sh NAME` builds it and puts `libNAME.so` into `lib/` (`put_libraries`), and `./build.sh programs` builds the libraries before the programs. A port's libraries are installed into the sysroot (`Output/picolibc/usr/lib`) by `./ports.sh`, and `compile.sh` puts every `*.so` there into `lib/` again.

- **Compiled `-fPIC`** (CMake does that for a `SHARED` target); the programs themselves are `-fno-pic`.
- **Linked** by `ld` itself: `-m elf_i386` (`elf_x86_64` in the 64-bit image) `-shared -soname=libNAME.so --hash-style=sysv -z now -z relro -z separate-code -z noexecstack`, with libgcc inside. QKernel looks symbols up through `DT_HASH` (so `sysv`, not GNU hash), binds everything at load (`-z now`: there is no lazy binding), makes `PT_GNU_RELRO` read-only afterwards, and needs code on pages of its own (`separate-code`): a page is either shared code or read-only data or private writable data.
- **No version in the name** for QOS's own libraries and the ports in `lib/`: `libz.so`, not `libz.so.1` (`CMAKE_PLATFORM_NO_VERSIONED_SONAME`): a file name on the QOS volume, where `lib/` is, has at most 12 characters. The soname is what the program's `DT_NEEDED` says, and so the file name QKernel searches for. On the data partition (FAT32, long names) a versioned name (`libssl.so.3`) is fine: any name with `.so` in it is a library.
- **The C library stays undefined** in the library (`malloc`, `printf`, `errno`, ...): see below.
- **Module exports**: a library may import them like a program (`libsyslog.so` links `netsockets`). A module's import library (`Output/libNAME.so`, made by `import_library` in `tools/build_lib.sh`) has the module's bare name as its soname, so the library's `DT_NEEDED` says `netsockets`, without `.so`; `import_library` also puts a link of that name into `Output/imports/`, and the program link has `-rpath-link Output/imports`, so `ld` finds it when it links a program against the library.

A program uses a library as on any system: `target_link_libraries(NAME PRIVATE syslog)` (`-lsyslog`), or `find_package(ZLIB)` / `-lz` for a port.

## The C library is the program's

A library doesn't bring its own C library. Every program links picolibc, `libposix` and `libqosrt` statically, and QKernel binds what a library uses from them to the program's copy: one heap, one `errno`, one `stdout` for the program and all its libraries.

That works because the program's symbols are looked up first (below), and because `ld` exports from the program, in its `.dynsym`, every symbol a shared library on its link line refers to. It only does that for the libraries it reads before the C library, so the link of QOS's compiler (`tools/qos-driver.sh`, under `i686-qos-g++`) reads the `DT_NEEDED` of every `.so` on the line, at any depth (`libcurl.so` → `libssl.so` → `libcrypto.so`), and puts them all in front of the system libraries, not `--as-needed`; then everything they use from the C library is pulled into the program and exported.

What follows from it: when a library starts using a C function the program didn't have yet, the program must be linked again (`./build.sh` the programs that link it); otherwise the load fails with that symbol as the unresolved import.

A variable defined in a library that the program uses directly (the program is not PIC) gets an `R_386_COPY`: the variable lives in the program's `.bss`, QKernel copies the library's initial (already relocated) value into it, and the library's own references, through its GOT, resolve to the program's copy too, because the program is searched first.

## Loading and linking (QKernel)

`program::load` (on the BSP, in `programs::run`) creates the program's address space, maps its `PT_LOAD` segments and reads them from the file, and then calls `linker::link` while the segments are still writable:

1. **The program's `PT_DYNAMIC`** (every program has one, from `user.ld`; an empty one means no imports): its symbol table, `DT_HASH`, `DT_REL` (in 64-bit `DT_RELA`)/`DT_JMPREL` and the `DT_NEEDED` names. The other width's relocation table, `DT_TEXTREL`, `DT_INIT`/`DT_FINI` refuse it.
2. **The libraries it needs**, breadth first: a `DT_NEEDED` name with `.so` in it (`libz.so`, `libssl.so.3`) is a library, found as in "Where a library is found" below and read through the module `fs`; each library's own `DT_NEEDED` the same way. A name already loaded in this link is that library again (as Linux matches a loaded soname), and so is a path already loaded under another name. A bare name is a module's import library and loads nothing (its symbols are module exports). There is no count of libraries per program or of `DT_NEEDED` per object: the link's tables grow on the kernel heap; what limits them is the argument block (each library takes an `arguments::Library`, 32 bytes in 64-bit, of `arguments::MAX_BYTES`, 4096, with the name and the arguments), and the library area. A name found nowhere refuses the program: "no library NAME".
3. **Its place.** Every library path in use (the path it was found at: the same file name in two directories is two libraries) has a place in a table shared by all programs, which grows (`qos/kernel/growing_table.h`: one heap block per slot, never moved or freed, a free slot reused); a full heap refuses the program. When a path that no program uses is loaded, its place gets an address in the library area `LIBRARY_START`..`LIBRARY_END` (`0xD0000000`..`0xDF700000`: above the heap and the thread stacks, below the largest stack, `qos/kernel/program.h`; program segments may not lie in it), for the size its file needs now: at random, the first one since boot up to 64MB above the area's start, each further one up to 1MB after the one before (random per boot, not per program: a choice, since the shared pages hold no absolute addresses and could be mapped at another address in each program); once that reaches the area's end, the lowest range no place in use has. The same library is at the same address in every program that uses it at the same time. When its last user ends, the place is forgotten altogether (the user's choice, 2026-12-24): snapshot, address, size and path; the next load reads the file again and places it anew, so a library replaced on the disk by a larger one is used as soon as no program has the old one loaded (before, its address and size were kept for the boot, and a larger file was refused until a restart: `curl`'s package with a larger `libcurl.so` made `curl` and `pkg` "not a valid program").
4. **Its snapshot.** If no program uses the library now (`UNUSED`), this link reads the file (checks: `ET_DYN`, the image's processor (i386 or x86-64), a sysv `DT_HASH`, every `PT_LOAD` on pages of its own, none both writable and executable, room for it in the library area) and keeps a snapshot of it: per page a frame (a table on the kernel heap, made with the place's address and freed with it), the code and read-only pages themselves, and for each writable page a *template* of its contents before relocation. If other programs use it (`RESIDENT`), the snapshot is there already and the file isn't read: one more user.
5. **Mapping.** The library's code pages (read + execute) and read-only pages (NX) are mapped `SHARED` from the snapshot: one copy in memory for every program, and `destroy_space` won't free them. Its writable pages are fresh frames of the program's own, copied from the templates (NX).
6. **Relocation**, the libraries first and the program last (so that an `R_386_COPY` copies a relocated value). Accepted: `R_386_RELATIVE` (add the library's base), `R_386_32`, `R_386_GLOB_DAT`, `R_386_JUMP_SLOT` (the symbol's address), and in the program `R_386_COPY`; in 64-bit `R_X86_64_RELATIVE` (base + addend), `_64`, `_GLOB_DAT`, `_JUMP_SLOT` and `_COPY`. Every relocation must land in a writable page of the object's own: since the code and read-only pages are shared, a relocation there would change them for every program, so it is refused (that is why `DT_TEXTREL` is). TLS relocations, `R_386_IRELATIVE`/`R_X86_64_IRELATIVE` (ifunc: its resolver would have to run in the kernel) and everything else refuse the program.
7. **Symbols** are resolved in this order: the program (its exported `.dynsym`), then the libraries in the order they were loaded (breadth first), then the module exports for programs (not the `MODULES_ONLY` ones), which resolve to the export's trampoline in the trampoline page at `0xDFF00000` (`INT 0x81`, `Docs/Modules.md`). An undefined weak symbol becomes 0; any other unresolved name refuses the program and is reported ("unresolved import NAME").
8. **Read-only afterwards**: the program's segments without `PF_W` (the program's GOT is in its read-only segment, `user.ld`) and each library's `PT_GNU_RELRO` (its GOT) lose their write bit (`paging::make_read_only`, which keeps NX). Once the program runs, neither it nor a library can redirect its imports.
9. **What the program is told**: the libraries' `DT_INIT_ARRAY` and `DT_FINI_ARRAY` (address and count each, already relocated), in dependency order (a library after the ones it needs), as `arguments::Library` entries next to the arguments at the top of the stack (`qos/abi/arguments.h`: `Block::libraries`, `library_count`). The places the program holds are kept with them in a `linker::Linked` on the kernel heap, `Program::libraries` (a copy made by `COPY_PROGRAM`/`fork` gets one of its own, `linker::retain`).

If anything fails, nothing stays: the program's space is destroyed with its private pages, and the places it claimed are released.

## Where a library is found

A choice of the user's (2026-12-23). Packages will be installed on the data partition (`data/...`), and they must not all be linked statically; `lib/` on the QOS volume has names of at most 12 characters and 25 places, so it can't hold them. So QKernel searches, for each `DT_NEEDED` name, and takes the first file that exists (`detail/search.cpp`, `program::Files::exists`: a regular file, no signature looked at yet):

1. **the program's own directory**: `data/bin/foo` needs `libx.so`: `data/bin/libx.so`;
2. **`../lib` when that directory is named `bin`**: `data/pkg/curl/bin/curl`: `data/pkg/curl/lib/NAME`; `data/bin/x`: `data/lib/NAME`; `bin/ls`: `lib/NAME`;
3. **`lib/`**, on the QOS volume, as before;
4. **the directories of `etc/libpaths`** (`linker::LIBRARY_PATHS_FILE`, `Src/libpaths` in `DATA_FILES`), in their order: one directory per line, from the root, `#` starts a comment, blank lines and a leading or trailing `/` don't matter. Its first content has `data/lib`, present (not commented out): it costs one look when 1-3 found nothing, and a program outside `data/bin` (`data/pkg/x/bin/x`) then finds what is shared in `data/lib` too.

**A library's own `DT_NEEDED`**: first the library's own directory, then the same four with the program's directories (as Linux without `RUNPATH` uses the executable's search). Since every library was found through the program's search, its directory is among those anyway; what looking there first changes is priority: a package's `lib/` binds its libraries to each other (`data/pkg/curl/lib/libcurl.so.4` takes `libssl.so.3` next to it) even when a file of that name lies earlier in the program's order (next to the program). And since a name already loaded in this link is that library again, a program that needs `libssl.so.3` itself still has one `libssl.so.3`, the one its own search found first: symbols are looked up in one order for the whole program (no scopes per library), so one file per name is what keeps that order meaningful.

**When `etc/libpaths` is read**: through `fs` (QKernel's `files::read`), at most once per link and only when the library's own directory and steps 1-3 had nothing for a name, and it is forgotten when the link ends. So most programs never read it, a change counts from the next program on, and QKernel keeps no state about it, watches nothing, and has nothing to reload: the kernel tries once and says what happened. A missing or unreadable file means no extra directories.

**Links**: `etc/links.conf`'s links in a path are followed by `fs` as before (`data/y` a link to `data/x`: `data/y/bin/prog` finds `data/y/lib/libt.so.1`, a place of its own, keyed by that path). A link as the last part of a library's path (`libz.so.1` a link to `libz.so`) isn't taken: `fs::status` gives the link itself, which isn't a regular file (as before, also for programs).

**Signing** is unchanged: a program of clearance 0-2 is read through `SignedFiles` in its strict mode, so every file of its load is checked, wherever the search found it (a library next to it too); for clearances 3-9 every file but the program's own is checked if signed (`SignedFiles` is told the program's path, no longer "the files in `lib/`"), so a snapshot is marked checked wherever it came from. A library is checked when it is read, not when the search looks whether it exists: an unsigned or refused file is not skipped for the next directory, it refuses the program (on a release image).

**Security**: whoever can write a directory the search looks in can provide libraries for the programs that search it. For the program's own directory and its `../lib` that is the same as being able to replace the program itself; `etc/libpaths` and `lib/` affect every program that gets that far. For clearances 0-2 nothing unsigned gets in either way (on a release image).

## Constructors and destructors (the program)

QKernel runs none of a library's code. The program's `_start` (`Src/user/runtime/crt0.cpp`) gets the argument block and runs, front to back: its own `.preinit_array`, then each library's init array in the order the block lists them, then its own `.init_array`; then `main`. At the exit (picolibc's `exit`), after the `atexit` handlers and the program's own destructors, a destructor of priority 101 in the runtime runs the libraries' fini arrays: the last library first, each back to front. `DT_INIT`/`DT_FINI` (the old single functions) and a library's own `DT_PREINIT_ARRAY` are refused: the toolchain doesn't make them.

## When the program ends

`program::free_memory` (on the BSP, once the program no longer runs) destroys its space, which frees its private pages (the libraries' writable copies) but not the `SHARED` ones, and calls `linker::release` with the places it held. Each place's user count goes down; the last user's release sets it `FREEING`, frees the snapshot's frames and table, and then forgets the place (`forget_place`: its path and address too; the slot is free, and so is its range of the library area). A link that fails while making a snapshot forgets its place the same way. The next program that needs the library reads the file again and gets an address for it then. A library on the disk that is replaced while programs use it is therefore seen once all of them have ended, whatever its size.

## Several processors

The places are shared by every program and are under their own spin lock (`places_lock`), held only for short updates: finding or adding a path, assigning an address, counting users. A place is `UNUSED`, `LOADING` (one link is making its snapshot; another link that needs it waits, spinning), `RESIDENT` or `FREEING` (being freed; a link that needs it waits). Everything else of a link is its call's (`Link`, on the stack, its tables on the kernel heap). Loading itself still happens on the boot processor only: copying the templates goes through `SCRATCH_PAGE`, which is the BSP's (`qos/kernel/paging.h`). Releasing happens there too (`free_memory`).

## Limits

| What | Limit | Where |
|---|---|---|
| libraries per program, `DT_NEEDED` per object | none of their own: their entries share `arguments::MAX_BYTES` (4096) with the name and arguments, 32 bytes each in 64-bit (16 in 32-bit) | `qos/abi/arguments.h` |
| size of a library | the room left in the library area (its snapshot table, a frame per page, is on the kernel heap) | `places.cpp`, `has_snapshot_table` |
| libraries in use at once | none of their own: a slot each on the kernel heap (reused once free), and the library area | `places.cpp` |
| the library area, all paths together | `0xD0000000`..`0xDF700000` (247MB, the same in the 64-bit image), a library's range free again once no program uses it; the first library up to 64MB in and up to 1MB between two (random). The real limit on how many different libraries can be in use at once | `program::LIBRARY_START`/`END` |
| `PT_LOAD` per object, program headers per file | 8, 16 (the ELF files QOS's toolchain makes have 4) | `link.h`, `program::MAX_PROGRAM_HEADERS` |
| path length | none (on the kernel heap) | |
| file names | 12 characters, 25 files in `lib/` (the QOS volume); long names on the data partition | the file systems |
| not supported | TLS, ifunc, `DT_TEXTREL`, `DT_RELA` in 32-bit (`DT_REL` in 64-bit), `DT_INIT`/`DT_FINI`, lazy binding, GNU hash, `dlopen`, `RUNPATH`/`$ORIGIN` (the search above instead), a link as a library's file | |

## Adding a library

1. `Src/user/libraries/NAME/CMakeLists.txt` with `add_library(NAME SHARED ...)`, its public headers with `target_include_directories(NAME PUBLIC include)`, and the modules it imports with `target_link_libraries(NAME PRIVATE MODULE)`.
2. Add `NAME` to `LIBRARIES` in `tools/build_lib.sh`, then `./build.sh NAME`.
3. In the program: `target_link_libraries(PROGRAM PRIVATE NAME)`, then `./build.sh NAME PROGRAM`. Rebuild the programs that link it whenever the library starts using a C function they may not have.
4. Check: boot it and look for "no library" or "unresolved import" in `serial.log`; `readelf -d Output/PROGRAM.prt` shows its `NEEDED`, `readelf -r` on the library shows its relocation types.
