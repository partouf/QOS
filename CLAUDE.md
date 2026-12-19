# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Overview

QOS is a hobby x86 operating system (c. 2004, originally all NASM), now mostly freestanding C++26. It boots as an IDE disk (the image `Output/qos.img`): boot sector and stage 1 in NASM, stage 2 (C++, protected mode, loads QKernel and the modules `pci`, `ata` and `fs` through the BIOS), then QKernel at 1MB, which loads the other modules and the programs from the disk through `fs` (the disk on IDE or AHCI: `ata` drives both): paging, ring 3 programs (ELF, hosted C++ with QOS's own runtime and picolibc as the C library), ring 0 modules (relocatable ELF, exports called by programs and other modules), events, the APIC with a timer and the keyboard. Some comments and strings are in Dutch.

Reference documentation, read the part you work on:

| Document | Contents |
|---|---|
| `Docs/Build.md` | how the build is put together, tools, compiler flags, programs with CMake (`cmake/`), the compiler `i686-qos-g++` (`tools/make_toolchain.sh`), the C++ environment (no runtime, calling convention), header layout, `qosfs`, reading generated code |
| `Docs/Running.md` | `run.sh` options, the expected boot output, QEMU/KVM/Bochs notes, debugging |
| `Docs/DiskImage.md` | sector layout, the core files, size limits, the on-disk format definitions |
| `Docs/BootFlow.md` | boot sector to QKernel, GDT selectors, stage 2 sections, memory map at runtime |
| `Docs/Kernel.md` | paging, frames, stacks, system calls, ring 3, the program loader, events, ACPI/APIC, interrupts, CPUID |
| `Docs/HighMemory.md` | memory above 4GB: low and high frames (`qos::frames`), what may be high (only programs' pages), frame numbers instead of addresses, `data/test/frametest` |
| `Docs/Modules.md` | the module system, the export ABI, every module, QKernel's own included |
| `Docs/ModulesReview.md` | a review of the modules' typing and C++, of before their split into files: which points are still open |
| `Docs/UserPrograms.md` | every program in `bin`, the runtime, streams, `print` ({fmt}), arguments, `<filesystem>`, the heap |
| `Docs/SharedLibraries.md` | shared libraries for programs (`lib/*.so`): building them, the C library from the program, how QKernel loads, places, shares and relocates them, constructors, limits |
| `Docs/SharedCode.md` | NASM conventions; VGA, UART, IDT, BIOS calls, block devices, file systems, config files |
| `Docs/SMP.md` | the plan for running on every core (starting the APs, per-CPU data, work on all cores) |
| `Docs/StartingCores.md` | how starting the other cores works, explained from scratch |
| `Docs/Perf.md` | the plan for performance counters (a module `perf`, running a function on every core) |
| `Docs/Cooperative.md` | the plan for cooperative multitasking on chosen cores (shared cores, programs opting in, yield points) |
| `Docs/Threads.md` | threads in programs: the choices and their costs, what is decided (placement) and built (QKernel's module `threads`: `start`, `exit`, `join`, `self`) |
| `Docs/ThreadsWalkthrough.md` | threads as built, through the code with diagrams: starting and placing one, its life on a core, waiting (`tasks::Waiter`, `BLOCKED`), ending (`end_all`, `END_VECTOR`), locks, the test |
| `Docs/Fat16.md` | the plan for a minimal FAT16 in the module `fs`, with the format and references |
| `Docs/Fat32.md` | FAT32 in the module `fs`, next to FAT16: what differs, the shared entry code, the test images (`tools/make_fat32.sh`) and results |
| `Docs/Tcp.md` | TCP in `netstack`: the design (a pure state machine, receiving never sends, `step()`, slots, `etc/tcp.conf`, sockets, telnet for `netterm`), its tests and what changed while building it |
| `Docs/PosixSockets.md` | the design of BSD sockets for programs in libposix, on top of `netsockets` |
| `Docs/Partitions.md` | reading MBR and GPT partition tables in `ata`, the partition exports and raw access, their tests (the formats: `Docs/references/MbrAndGpt.md`) |
| `Docs/PartitionedDisk.md` | QOS and a FAT32 data partition on one disk: built, the data partition mounted at `data` with QOS still at sector 0 (`tools/make_data_disk.sh`, `Output/disk.img`); draft, booting from a partition (each boot stage), updating only QOS's partition, moving the E-350, open questions |
| `Docs/StartingPrograms.md` | system calls carried out on the boot processor (how an AP hands a call over, which calls stay on the caller's core and why), and the calls `RUN` and `STATUS` for starting programs from programs (waiting is the caller's), copies of a program (`COPY_PROGRAM`, `fork`) |
| `Docs/LongMode.md` | plan: 64-bit, QKernel and the modules as 64-bit code (decided): the processor's setup step by step (CPUID, four-level page tables, `CR4.PAE`, `EFER.LME`, `CR0.PG`, a code segment with `L` = 1, IDT and TSS in their 64-bit form), what 64-bit mode gives and takes away (registers, opcodes, canonical addresses, `FS`/`GS` bases, FPU), what changes in QOS's setup code, the steps, the open choices |
| `Docs/RtosLandscape.md` | research: other RTOSes, why adoption is limited, what it means for QOS |
| `Docs/FsLayers.md` | file layers: per-program mount points in the module `fs` (`/tmp` in memory, `/dev`, `/proc/self`), opt-in, what libposix mounts; links for every program from `etc/links.conf` (`bin/ln`), which `fs` follows |
| `Docs/Random.md` | QKernel's module `randomness`: random numbers on any processor (the E-350 has no RDRAND): TSC against HPET jitter and RDSEED/RDRAND, BLAKE2b into a seed for ChaCha20 (Monocypher); its users (`/dev/urandom`, `getentropy`, `netstack`) |
| `Docs/Ui.md` | draft: a text-mode UI module for programs (`ui`): windows and widgets (tables, lists, meters, menus, dialogs), layout by rules, colours by role, events; programs never touch cells, colours, keys or the screen (drafts `qos/modules/ui.h`, `qos/runtime/ui.h`) |
| `Docs/Graphics.md` | graphics video modes (a pixel framebuffer): built, the terminals drawn in a picture (`channels` with `radeon` or `bochsvga`); plan: setting a mode (VBE in stage 2 or early QKernel, v8086, an x86 emulator, Bochs VBE, native, GOP), handing it over in `BootInfo`, mapping and write-combining (PAT), text drawn with a font (QKernel's output, halt lines, `channels`), choosing the mode; programs only get buffers: the module `display` and its API (surfaces, a canvas) |
| `Docs/Radeon.md` | the module `radeon`: the E-350's GPU (Evergreen "Palm") filling and copying memory itself: the steps, what is built, its registers as the BIOS left them |
| `Docs/Sound.md` | sound: the module `hdaudio` (HD Audio controllers, samples of 16 bits, stereo, 48 kHz), HDMI sound through the module `radeon`, `/dev/dsp` for Linux programs (mplayer plays with sound), recording it in QEMU |
| `Docs/Editor.md` | plan: a full-screen editor (BusyBox `vi` through `bin/linux` tried: `poll` and write bits missing; static Linux builds, native vim/nano with ncurses, Neovim's UI through `uv_spawn`), what the terminal in `channels` lacks |
| `Docs/Compositor.md` | plan: several programs' pictures on one screen, side by side (no overlap): how a program says where without coordinates, no room, terminals, where the pixels live, focus, `/dev/fb0` |
| `Docs/TextBrowser.md` | ELinks, a text web browser (`data/bin/elinks`, the port `elinks`): using it (HTTPS needs `/etc/ssl/cert.pem`, through a link), its patch and why, what was checked, what is missing (colours, line drawing) |
| `Docs/Ncurses.md` | investigation: what ncurses needs (a terminal emulator in `channels`, raw keyboard input, termios in libposix, the port), text mode and semi-graphical (colours, line drawing) |
| `Docs/Zig.md` | a Zig on the build machine that targets QOS (`x86-qos`, zig-bootstrap in `ports/zig-bootstrap-0.17.1` with LLVM's QOS target), Zig's `std` on QOS's libc, the libposix calls added for it |
| `Docs/Neovim.md` | Neovim 0.13 built for QOS with its `build.zig` and the QOS Zig (`ports/neovim/`: patches, `build.sh`), running `--headless`; the libposix it needed (pthreads, then for one thread, in-program pipes, `sigaction`, `uname`, ...); no UI yet |
| `Docs/LinuxPrograms.md` | `bin/linux`: running 32-bit Linux programs (a layer in ring 3): system calls through `AT_SYSINFO`, loading, what isn't there yet |
| `Docs/LinuxGraphics.md` | Linux programs that draw without X: built, `/dev/fb0` written and mapped (Doom runs, ffmpeg and mplayer play video: the module `display`, `bin/linux`); to do, mpv, SDL2, in order of difficulty |
| `Docs/Usb.md` | investigation: a native USB keyboard (xHCI/OHCI/EHCI, BIOS handoff, hubs, HID boot protocol, polling or MSI, the E-350's G19 on the ASMedia xHCI) and the Logitech G19's LCD (046d:c229: the frame format, brightness, keys) |
| `Docs/APIC.md`, `Docs/OpenWork.md`, `Docs/FileSys.txt` | the APIC plan, open work, the file system format |

Skills (`.claude/skills/`): load the one that covers the work before starting on it. **The design is the user's:** no fundamental change (to the kernel above all) without a new choice by the user (skill `qos-kernel`).

## Build

`./compile.sh` builds everything (about 50 s) into `Output/qos.img`. `./build.sh PART...` rebuilds single parts and puts them into the image with `qosfs`. `QOS_64=1` in front of `./build.sh kernel` and `./run.sh`: the 64-bit image `Output/qos64.img`, being built step by step (`Docs/LongMode.md`). QKernel pages with PAE and NX by default; `QOS_PAE=0` in front of either builds it with classic paging (`qos/kernel/paging.h`); give it to every build of that image. Both share `tools/build_lib.sh` (build functions; the lists `MODULES`, `PROGRAMS`, `DATA_FILES`, `KERNEL_MODULES`). `./clean.sh` removes `Output/`. `./ports.sh NAME` downloads and builds a third-party library (`ports/NAME.sh`, e.g. zlib) into the programs' sysroot, on request only (`Docs/Build.md`, "Ports"). The host tests (`tools/tests/run.sh [NAME...]`: the pure parts, such as `netstack`'s protocols and TCP state machine, built with the host compiler and the sanitizers) run without QEMU; run them after changing those parts; `tools/tests/partitions.sh` checks the partition table reader against images made with `sfdisk`/`sgdisk`. There is no linter; `compile.bat` is the 2004 version and no longer works.

Tools: `nasm` is not on `PATH` (default `/opt/compiler-explorer/nasm-2.16.01/bin/nasm`); `g++` is gcc 16.2 from `/opt/compiler-explorer/gcc-16.2.0`; programs are built with QOS's own compiler, `Output/toolchain/bin/i686-qos-g++` (the host gcc with a specs file, `tools/make_toolchain.sh`), through CMake and Ninja (`cmake/`, in `Output/cmake`), their C library picolibc with Meson (`MESON=`, else `meson`, else `uvx meson`). The host tool `qosfs` (`tools/qosfs/`, written separately: change it only when the on-disk format changes, as for the module flag and the owning group: `put -x`/`-m`/`-g GROUP`, `chmod +x|-x|+m|-m`, `chgrp GROUP`; the build gives modules group 1, everything else 4) is not built by the scripts: `cmake -S tools/qosfs -B Output/qosfs -G Ninja && cmake --build Output/qosfs` (again after `./clean.sh`), or `QOSFS=path`. Override tools with `NASM=`, `CXX=`, `LD=`, ...

### Which build (follow this after every change)

**Never rebuild the whole image (`./compile.sh`) when only modules (`mods/startup` included), programs, QKernel or data files changed:** not for a change, not for a test run, not to get a fresh image or to undo a test. Use `./build.sh PART`, and for a fresh image the reference copy (step 3). `./compile.sh` is only for the "anything else" row; `TEST_BUILD=1 ./compile.sh` only when that row applies and test code must be in the reference image.

1. Pick the command from what changed (several parts in one call: `./build.sh kernel fs ls`):

   | Changed | Run |
   |---|---|
   | only `Src/user/NAME/` | `./build.sh NAME` |
   | only `Src/user/libraries/NAME/` (a library for programs, `lib/libNAME.so`) | `./build.sh NAME` plus the programs that link it |
   | only `Src/modules/NAME/` | `./build.sh NAME` |
   | a module's interface `qos/modules/NAME.h` | `./build.sh NAME` plus every module and program that includes it (`grep -rl 'qos/modules/NAME.h' Src/user Src/modules`), or `./build.sh modules programs` |
   | `Src/cpp/kernel/`, `qos/kernel/`, QKernel's entry code and linker script (`Src/Root/qkernel.*`, `Src/Root/ap_start.asm`, and the `Src/include/*.inc` that only they include), `third_party/monocypher/` | `./build.sh kernel` (QKernel is a core file: put with `--force`; stage 2 finds it by name, so it may move) |
   | the interface `qos/modules/NAME.h` of one of QKernel's own modules (`KERNEL_MODULES` in `tools/build_lib.sh`) | `./build.sh kernel` plus the modules and programs that include it |
   | `Src/cpp/module/` (the module runtime) | `./build.sh modules` |
   | `qos/net/` | `./build.sh` the modules that include it, directly or through `qos/modules/netdev.h` |
   | `Src/user/runtime/` (with its `include/`), `Src/user/compat/` (libposix, libpthread and the compatibility headers), `Src/user/user.ld`, `qos/runtime/`, `third_party/fmt/`, `third_party/libstdc++/`, `third_party/picolibc/`, `third_party/musl/`, `cmake/`, `tools/make_toolchain.sh`, `tools/qos-driver.sh`, a program's `CMakeLists.txt` | `./build.sh programs` (picolibc, `Output/libposix.a` and `libqosrt.a` are rebuilt first when their sources changed) |
   | a file that goes into `etc/` (`DATA_FILES` in `tools/build_lib.sh`) | `./build.sh data` (puts them back as in `Src/`: the motd counter starts over) |
   | in `tools/build_lib.sh`, only the lists (`MODULES`, `PROGRAMS`, `LIBRARIES`, `DATA_FILES`) or one part's own build lines (a module's extra sources or import libraries in `build_module`) | `./build.sh` the parts concerned (`data` for `DATA_FILES`) |
   | `Src/cpp/interfaces/NAME.cpp` (the caller's side of a module's interface) | what is built with it: `./build.sh programs` (in `libqosrt.a`), or the modules that name it in `tools/build_lib.sh` (`$NETSTACK_CALLS`) |
   | `Src/cpp/config/config_*.cpp`, `qos/config_reader.h`, `qos/config_file.h` | `./build.sh netstack hotkeys startup` (who uses them: `$CONFIG_FILE` in `tools/build_lib.sh`) |
   | anything else: the rest of `Src/cpp/common/`, the basic headers `qos/*.h`, `qos/abi/`, `qos/storage/`, `Src/cpp/stage2/`, the other NASM files (`Src/*.asm`, `Src/Root/`, `Src/include/`) and linker scripts, `tools/cxxflags.sh`, the rest of `tools/build_lib.sh` (shared flags, the build functions themselves, the image layout), `compile.sh` | `./compile.sh` |

   A new module: add it to `MODULES` and `build_module` in `tools/build_lib.sh`, then `./build.sh NAME`. A new program: `Src/user/NAME/CMakeLists.txt` (programs are built with CMake, `Docs/Build.md`), add it to `PROGRAMS`, then `./build.sh NAME` (QKernel reads it from the disk); a test program to `TEST_PROGRAMS` instead: never on the QOS volume, it goes into `test/` on the FAT32 data partition of a test disk, `tools/make_test_disk.sh` (`Output/test.img`, the flashable QOS plus the tests; programs find them as `data/test/NAME`; real programs the system can do without go into `data/bin`, which is in `$PATH` (ours: `DATA_PROGRAMS` instead of `PROGRAMS`; the ports'), what they read into `data/share`; onto the E-350 with `tools/probe.py HOST --put Output/NAME.prt data/bin/NAME --executable`; `./build.sh NAME` refreshes it when it exists; `bin` has few places left, see Limits). A new library for programs: `Src/user/libraries/NAME/CMakeLists.txt` (`add_library(NAME SHARED ...)`), add it to `LIBRARIES`, then `./build.sh NAME`.
2. If `build.sh` ends with "The exports of ... changed", also rebuild what imports them (`./build.sh modules programs`, or `./compile.sh`).
3. Test: boot with `./run.sh --headless FILE` (an IDE disk), read `serial.log`. For a fresh image, copy `Output/reference/*.img` (kept by every `./compile.sh`; `TEST_BUILD=1 ./compile.sh` when test code is in it) back to `Output/` and `./build.sh` what changed since (it can be many commits old: compare its date with `git log`), instead of a full build. Temporary test runs go into `mods/startup` (`./build.sh startup`), and are taken out again afterwards (`./build.sh startup` once more).
4. No full build as a final check: not before a commit, not before a flash. Build only the parts whose files changed. (Only `./compile.sh` rewrites `Output/compile_commands.json`.)

## Running

`./run.sh` boots `Output/qos.img` as an IDE disk in QEMU with KVM, the host's CPU (`-cpu host`; `CPU=model` for another) and 6 processors (the boot shares the first AP among the programs that allow it, the shell and what it starts included, the others take a core each: `mods/startup`; `SMP=1` for one: then no program runs, since programs only run on the APs); `--usb` adds an xHCI controller with a USB keyboard (`USB_HUB=1`: behind a hub); `--ahci` puts the disk on a SATA (AHCI) controller instead (a `q35` machine; `ata` drives it with DMA), `--memdisk` boots it as GRUB does on real hardware (Syslinux's memdisk, the image in memory, a q35/AHCI machine; `sudo tools/grub_install.sh` puts QOS into this host's BIOS GRUB menu, `Docs/Running.md`), `--headless FILE` boots without a window, waits `WAIT` seconds, saves a screenshot and quits (`KEYS="h i ret"` types keys first), `IMG=path` boots another image, `--gdb` waits for gdb. COM1 goes to `serial.log` (everything on the screen from stage 2 on): read it to check a run. The expected output and the rest: `Docs/Running.md`.

## Rules

- **Header layering** (`Src/cpp/include/qos/`, enforced by the build): `qos/` basics for everyone, `abi/` contracts between two sides, `storage/` stage 2 and modules, `net/` network modules (`NetworkDevice`), `boot/` stage 2 only, `kernel/` QKernel only, `runtime/` programs only, `modules/` the module interfaces, plain C++ that includes nothing from `qos/`. Namespaces follow it (`qos::storage`, `qos::runtime`, ...). Details: `Docs/Build.md`.
- **No global constructors in stage 2 or QKernel** (the link fails): globals there must be constant-initialised (all members initialised, or none so it lands in `.bss`). Programs do run constructors.
- **Freestanding:** stage 2 and QKernel have no C/C++ runtime; modules are compiled hosted (`QOS_MODULE_FLAGS`: `std::string`, `std::vector`, ...) with the module runtime (`Src/cpp/module`: `operator new` on the kernel heap through QKernel's module `memory`, the `std::__throw_*` functions); none has exceptions or RTTI. Functions NASM calls are `QOS_C_CALL` (`regparm(3)`). C++ assumes DS and SS have base 0.
- **Limits:** stage 2 at most 11 sectors (checked); QKernel at most 1MB with its `.bss` (it must end below 2MB); modules that QKernel loads at most 128KB (its file buffer, `files::WHOLE_MAX`; not the ones stage 2 loads; programs are read straight into their pages, no limit); shared libraries in `lib/`, at most 16 per program and 4MB each, in `0xD0000000`..`0xDF700000` (`qos/kernel/linker.h`); disks at most 65535 sectors (32MB); an export at most 8 argument words; 25 files per directory, names 12 characters.
- **Modules:** interface in `qos/modules/<name>.h` (namespace = module name, declarations only, except `inline` overloads of one statement that turn a struct into a span or split a number; one that does more is defined in `Src/cpp/interfaces/<name>.cpp`); exports are Itanium-mangled names, `MODULES_ONLY` for anything programs must not call. `<name>_module.cpp` holds only the exports, their table, `init` and the conversions between the ABI and the module's own types (handles to indices, structs copied in and out, results encoded); the module's code goes into files named for what they do, in namespaces of their own (`fs::disk`, `pci::config`), working with typed values, so it stays nearly cast-free. Programs use streams (`qos::runtime::stream::out()`/`err()`, `qos::runtime::print`), not `DEBUG_PRINT`; exit code 0 is success.
- **The on-disk format is defined three times** (`Src/include/fs.inc`, `qos/storage/fs.h`, `tools/qosfs/src/format.h`): keep them in sync.
- **Events** (`qos/modules/events.h`): 32-byte messages (topic, kind, key, a kernel-set `sequence`, `std::uint64_t data[2]`), the same layout for 32- and 64-bit code, at most one pointer (widened to 64 bits); delivered in order, merged only on `MERGE` topics; publish after the action.
- **Code style:** names say what a thing is or does (questions as `is_...`/`has_...`); per-file helpers in a named `qos::<module>::detail` namespace (not anonymous); no `using X::Y;` shortcuts; no implementation in headers unless it's a template (or must be `constexpr`): declare there, define in a `.cpp`; comments only where the name can't say it.
- **Inline asm only when there is no other way:** not for what C++, an existing QOS function or a compiler builtin can do; what remains goes into one small named function.
- **No x87 or SSE in ring 0** outside `qos::fpu` (checked by the build, QKernel and modules): the registers are the running program's. The compiler makes a 64-bit `std::atomic` with the x87: use `qos/kernel/atomic64.h`.
- **Interrupts:** the kernel runs with IF = 1 after the timer starts, programs too; system calls, module calls and handlers run with IF = 0. Code an interrupt handler can also reach must run under `qos::interrupts::Off`, or, if other processors reach it too, a `qos::SpinLock::Hold` (interrupts off + the lock; the event system does). Never one lock around a whole module: each module and subsystem locks its own state, only as long as needed (`ata`: cache lock + a lock per channel).
