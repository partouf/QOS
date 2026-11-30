# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Overview

QOS is a hobby x86 operating system (c. 2004), originally written entirely in NASM assembly. It boots from a 1.44MB floppy image, loads a kernel ("QCore") using its own simple filesystem, enables A20, sets up a GDT and switches to 32-bit protected mode. Stage 2 of QCore is now mostly freestanding C++: it installs an IDT, detects CPU features and prints to the VGA text screen. Some comments and strings are in Dutch.

## Build

Build with `./compile.sh`. It writes `Output/qos.img` and `Output/floppy.img` (the same image padded to 1.44MB for QEMU), stops at the first error, and prints the stage 2 size. `Output/` is generated and ignored by git (`.gitignore`). `./clean.sh` removes `Output/` (and nothing else).

Tools (override with `NASM=...`, `CXX=...`, `LD=...`, `OBJCOPY=...`, `OBJDUMP=...`):
- `nasm` is not on `PATH` on this machine. The default is `/opt/compiler-explorer/nasm-2.16.01/bin/nasm`; other versions are in `/opt/compiler-explorer/nasm-*`.
- `g++` is gcc 14.2 from `/opt/compiler-explorer/gcc-14.2.0`. `ld`, `objcopy` and `objdump` come from the system binutils.

How the image is put together:
- **Everything except stage 2** is assembled by NASM as flat binaries (`.prt`). The parts are concatenated **in a fixed order** into the image. That order is the on-disk sector layout, so it matters.
- **Stage 2 and QKernel** are linked programs, built by `link_program` in `compile.sh`. Every `.cpp` in their source folders is compiled to an ELF object (`Output/obj/<name>/`), the entry code is assembled with `nasm -f elf32`, and `ld -T` links them with the program's script. That produces `Output/<name>.elf`, a link map `Output/<name>.map` and `Output/<name>.gc` (sections removed as unused); `objcopy -O binary` makes the flat part `Output/<name>.prt`, and `objdump -d -C` writes a disassembly to `Output/<name>.lst`. Only the objects built in this run are linked, so stale objects in `Output/obj/` are harmless.
  - Stage 2 (`corestg2`): `Src/Root/corestg2.asm`, `Src/Root/corestg2.ld`, `Src/cpp/common/` + `Src/cpp/stage2/`.
  - QKernel (`qkernel`): `Src/Root/qkernel.asm`, `Src/Root/qkernel.ld`, `Src/cpp/common/` + `Src/cpp/kernel/`.
  - Code in `common/` (VGA, memory functions, C++ runtime, IDT, CPUID) is compiled into both programs; each has its own copy and its own state.

`compile.bat` (Windows) is still the 2004 version and can no longer build stage 2.

There are no tests and no linter.

### C++ code

- Flags live in `tools/cxxflags.sh` (shared by `compile.sh` and `tools/cpp2asm.sh`): `-m32 -march=i686 -Os -ffreestanding -std=c++26`, no exceptions/RTTI/stack protector, plus:
  - `-march=i686`: the C++ code needs a Pentium Pro (P6) or newer. g++ uses `cmov` (on a Pentium, stage 2 stops with `#UD` in `BiosDisk::read`), and paging uses `invlpg` (486+). Stage 1 checks for this before it loads anything: if CPUID is missing or doesn't report `cmov`, it prints "Needs an i686 CPU" and halts.
  - `-masm=intel`: inline asm in the headers is written in Intel syntax.
  - `-mpreferred-stack-boundary=2`: nothing keeps the QOS stack 16-byte aligned.
  - `-fvisibility=hidden`: symbols are internal unless marked `QOS_EXPORT`, which marks the interface NASM code may use (like a PE export table).
  - `--param=min-pagesize=0`: otherwise GCC warns about pointers to low addresses (BIOS data area, IVT).
  - `-ffunction-sections -fdata-sections`: one section per function and variable, so that `ld --gc-sections` (in `link_program`) drops whatever nothing reaches from `_start`. `Output/<name>.gc` lists what was removed. Both linker scripts `KEEP` the entry code and `.init_array`: without that, `--gc-sections` would silently drop global constructors and the guard against them would no longer fire.
- Stage 2 may use at most 11 sectors (5632 bytes); `compile.sh` prints its size and fails above that. Stage 2 is built with `-Os` because it is a boot loader with a fixed size limit. With the BIOS disk and file system code (plus the tests in `kmain`), `-Os` gave 4208 bytes (9 sectors), `-O2` 5151 and `-O3` 5259 (11 sectors, the limit): at `-O3` g++ unrolls the fixed-length name comparisons in `QosFs`. It is now about 4.7KB (10 sectors) with `--gc-sections`. A later, bigger kernel loaded by stage 2 has no such limit and can use `-O3`.
- Nothing comes from a C or C++ runtime. GCC's header-only freestanding standard headers (`<cstdint>`, `<array>`, `<string_view>`, `<cpuid.h>`, ...) can be used. `memcpy`/`memset`/`memmove`/`memcmp`/`memchr` are in `Src/cpp/memory.cpp`. Virtual functions work. `Src/cpp/cxxabi.cpp` provides `__cxa_pure_virtual` and `std::terminate` (both trap, showing up as `#UD`); with `-fno-exceptions`, library code that would throw, such as `std::string_view::substr`'s range check, calls `std::terminate`. Global objects must be constant-initialised: nothing runs global constructors (`.init_array`). Both linker scripts collect `.init_array`/`.ctors` and fail the link with "global constructors are not supported" if anything is there. Typical cause: a struct with member initialisers for some members but not for an array member. Either initialise every member (the object goes to `.data`, i.e. into the image), or none (it goes to `.bss`, zero, no bytes in the image; `BootInfo` does this). A missing runtime function shows up as an `undefined reference` at link time.
- Headers live in `Src/cpp/include/qos/` (include as `"qos/qos.h"`).
- Calling convention: functions NASM calls are `QOS_C_CALL` (`extern "C"`, `QOS_EXPORT` and GCC's `regparm(3)`; `QOS_CALL` is the same without `extern "C"` and export). Arguments arrive in `EAX`, `EDX`, `ECX`, the result is returned in `EAX`, and `EAX`/`ECX`/`EDX` may be overwritten. A `std::string_view` argument arrives as length in `EAX` and pointer in `EDX`. Without `extern "C"`, names are mangled (e.g. `square(int)` becomes `_Z6squarei`).
- C++ code assumes DS and SS have the same base. That holds (both 0); keep it that way.
- `QOS_ASM_COMMENT("text")` emits `; text` into generated assembly (only visible through `cpp2asm.sh`).

Reading the generated code:
- `Output/<name>.lst` and `objdump -d -M intel -C Output/<name>.elf` show the linked code with resolved addresses and demangled names; `nm -n Output/<name>.elf` lists every symbol (`<name>` is `corestg2` or `qkernel`).
- `tools/cpp2asm.sh [file.cpp ...]` (optional, not used by the build) writes g++'s assembly per file to `Output/asm/<name>.raw.s`, and a NASM translation by `tools/asmfilter.sh` to `Output/asm/<name>.s`. Stage 2 used to `%include` those translations before it was linked; the filter's header comment lists its rules (sections, data directives, `PTR` operands, prefixing file-local labels, ...).

## Running

- `./run.sh` boots `Output/floppy.img` in QEMU with KVM (`-enable-kvm -no-reboot`). Options:
  - `--build`: run `compile.sh` first.
  - `--headless FILE`: no window. It boots, waits `WAIT` seconds (default 3), saves a screenshot to FILE, prints the CPU registers and quits. It exits with status 1 if QEMU stopped early, which is usually a triple fault.
  - `--gdb`: start paused, waiting for gdb on `tcp::1234`.
  - Other arguments go to QEMU (e.g. `./run.sh -cpu host`), and `IMG=path` boots another image.
  It refuses to run without access to `/dev/kvm` rather than falling back to the emulator (see below).
- Bochs: `qos.bxrc` boots `Output/qos.img` as floppy A. Its `display_library: win32` setting is Windows-only.
- QEMU by hand: boot the padded `Output/floppy.img`. To check without a window, take a screendump through the monitor:
  ```sh
  qemu-system-i386 -drive file=Output/floppy.img,format=raw,if=floppy -boot a
  # headless: add `-display none -monitor stdio`, then type `screendump out.ppm` at the monitor
  ```
  Expected output: "Loading QOS v0.1", "Loading QCore...", "QCore v0.1", "Loading QCore2...", the 386/CPUID vendor lines, "Setting A20 line..." (all printed through the BIOS in real mode by stage 1), then from `kmain` in protected mode: "Test, test", "PAE: yes  NX: no", "square(7) = 0x00000031", "square_ptr(9, &local) = 0x00000051", then a disk test through the BIOS: the drive geometry ("Disk 0x00: 0050 cyl 02 heads 12 sectors"), a 20-block read across the end of track 0 and the boot signature, then file system lookups (`QCore2` found and compared with memory, `QCore` found, `nofile`, `bin/QCore2` and `nodir/x` not found), "Loading QKernel: <size> bytes", "Memory map: 07 ranges" and, from QKernel, "QKernel running at 0x001005xx, boot drive 0x00" and "Paging on: CR0=0x80010011 CR3=0x00105000, first 4MB mapped 1:1" the read-only range (".text, .rodata") and the physical memory map from the BIOS (with QEMU's default 128MB: usable `0`–`0x9FBFF` and `0x100000`–`0x7FDFFFF`, 127MB in total; `./run.sh -m 512` changes it), then the frame allocator's counts, a short allocate/free test and a mapping test (one frame mapped at `0x400000` and `0x80000000`, written through one and read through the other, then `0x400000` unmapped) and a stack test (4 pages at `0xE0001000`..`0xE0005000`, a function run on it with `call_on_stack`, then freed). The last two call the test functions in `Src/cpp/square.cpp`; the second writes through a pointer to a local variable of `kmain`. NX shows "yes" with `-cpu host`; QEMU's default `qemu32` model has no NX, and `-cpu 486` / `-cpu pentium` have no PAE either. After that the CPU halts in the `END` loop of `qkernel.asm` (EIP just above `0x100000`). A CPU exception instead prints a white-on-red `EXCEPTION <vector> <name>  ERR <code>  AT <cs>:<eip>` line and halts; look up the address in `Output/corestg2.lst`.
- Under KVM, `-cpu <model>` only changes what CPUID reports; the real CPU still executes everything, so instructions an old model lacks don't fault. To test an old CPU, run QEMU without KVM (TCG), e.g. `qemu-system-i386 -cpu pentium ...`: TCG emulates the model's instruction set (but not segment limits, see below).
- QEMU's default TCG emulator does **not** enforce segment limits or most descriptor checks, so a broken GDT entry can appear to work. Test GDT and segment changes with `-enable-kvm`, which runs on the real CPU, or in Bochs. `-d int` logging only works under TCG; under KVM, use gdb.
- Debugging: `-no-reboot -d int -D qemu.log` logs exceptions (look for `check_exception`), and in the QEMU monitor `info registers` shows the CPU state. To stop at stage 2's entry, start `./run.sh --gdb` and in gdb run `set architecture i386`, `target remote :1234`, `symbol-file Output/corestg2.elf`, `hbreak *0xa00` (or `hbreak kmain`), `c`.

## Disk image layout (1 sector = 512 bytes)

| Sector | Source | Contents |
|---|---|---|
| 1 | `Src/boot.asm` | Boot sector (`ORG 0x7C00`, ends with `0xAA55`) |
| 2 | `Src/vdir.asm` | VDIR drive table: directory count, volume name, then 18-byte directory records (name, filetable sector, options) |
| 3 | `Src/root.asm` | Root directory file table |
| 4 | `Src/bindir.asm` | `bin` directory file table (empty) |
| 5 | `Src/moddir.asm` | `mods` directory file table (empty) |
| 6–7 | `Src/Root/corefile.asm` | File `QCore`: stage 1 (`ORG 0x0600`, padded to 1024 bytes) |
| 8– | `Src/Root/corestg2.asm` + `Src/cpp/common`, `stage2` | File `QCore2`: stage 2, linked at `0x0A00` (`.text`, `.rodata`, `.data`; padded to whole sectors by `compile.sh`, at most 11) |
| after `QCore2` | `Src/Root/qkernel.asm` + `Src/cpp/common`, `kernel` | File `QKernel`, linked at `0x100000` (padded to whole sectors, at most 65535 bytes) |

The NASM parts pad themselves with `times N-($-$$) db 0`; if code grows past its padding, NASM fails with a negative `times` count. When a part changes size, update the sector numbers and spans that depend on it in `root.asm` (file entries: 12-byte name, attribute byte, start-sector word, span byte, offset word, size word) and in `vdir.asm`.

The root table has one entry per stage:
- `QCore` (`SEC1`/`SSP1`/`LEN1`, hand-written): sector 6, 2 sectors, 1024 bytes.
- `QCore2` and `QKernel` are generated. `compile.sh` links both programs first, pads them to whole sectors, and assembles `root.asm` with `-DQCORE2_SECTOR/_SECTORS/_SIZE` and `-DQKERNEL_SECTOR/_SECTORS/_SIZE`. `QCore2` starts at sector 8 and `QKernel` right after it. Without those defines `root.asm` fails with an `%error`.
- The `LNK_BootSct_` entry is left over from 2004 and unused.

Stage 1 and stage 2 are read with a single BIOS call on cylinder 0, head 0 (CHS sector = the entry's start sector), so each must lie within sectors 1–18. QKernel is read by stage 2 through `BiosDisk`/`QosFs`, across tracks and heads, so only the QOS format's 16-bit size field limits it (65535 bytes; `compile.sh` checks). For `QCore2` (sector 8 on) that means at most 11 sectors. It is loaded at `0x0A00`, and its `.rodata`/`.data` are copied to `0x2000`, so 11 sectors is also the most that fits in memory; `compile.sh` enforces it. `.rodata` + `.data` must also stay below 4KB, so they end before `.bss` at `0x3000`; `ld` reports an overlap if not. Stage 1 has 4 bytes free.

The filesystem format is described in `Docs/FileSys.txt`. Limits: 26 directories (25 in the VDIR table plus root), 25 files per directory, 255 sectors per file.

The on-disk structures are defined twice, kept in sync by hand: `Src/include/fs.inc` (NASM `struc`s `FS_VDIR`, `FS_DIR_ENTRY`, `FS_FILE_TABLE`, `FS_FILE_ENTRY`, plus the `FS_FILE`/`FS_DIR` macros that `root.asm` and `vdir.asm` use to write entries) and `Src/cpp/include/qos/fs.h` (packed structs in `qos::fs`, with `static_assert`s on sizes and offsets). `fs.inc` only defines symbols, so it can be included anywhere, including the boot sector. `boot.asm` and `file.inc` use its offsets (`FS_FILE_ENTRY.sector`, `FS_FILE_ENTRY_size`, ...). File entries (20 bytes): 12-byte name, attribute, start sector, span, offset, size in bytes. Directory entries in the VDIR table (20 bytes): 14-byte name, file table sector, 4 option bytes. Both tables have a 12-byte header (count, 11 unused bytes). When the code and `Docs/FileSys.txt` disagree, the code is right and the doc gets updated. attribute `FS_ATTR_CORE` (`0xFF`) marks the files the loaders accept.

## Boot flow

1. `boot.asm` puts the stack at `0x9000:0000` and reads sector 3 (the root table) to `0000:0600`. It searches the table for a 12-byte name `QCore` with attribute `0xFF`, loads that entry's sectors (stage 1 only) to `0000:0600` and jumps there, with the boot drive in `DL`.
2. `corefile.asm` saves the boot drive, prints the kernel ID, and loads the file `QCore2` (stage 2) to `OFFSET_STAGE2` (`0x0A00`) with `LOAD_FILE` (`Src/include/file.inc`). That re-reads the root table to `OFFSET_ROOTBUF` (`0x7E00`), searches it by name and attribute, and reads the file's sectors; if it fails, stage 1 prints "QCore2 not found or unreadable" and halts. Then it reads CMOS, detects the CPU (a 386 by the flags, then an i686: CPUID with `cmov`, otherwise "Needs an i686 CPU" and halt), prints the CPUID vendor string, and enables A20. It copies the GDT from `coregdt.inc` to `OFFSET_GDT` (`0x0500`). It then loads the boot drive into `DL` (stage 2 receives it there), patches the operand of the far `JMP` at `GDT_INSTALL_END` at runtime to `0x0008:OFFSET_STAGE2`, sets CR0.PE and jumps. Stage 1 and stage 2 don't use paging; QKernel turns it on.
3. Stage 2 starts at `_start` in `corestg2.asm` (the linker script puts its `.entry` section first, at `0x0A00`). It loads DS, ES, FS and GS with the flat data selector `0x20`, SS with the stack selector `0x10`, and sets ESP to `0x9FC00` (just below the BIOS's extended data area at the top of conventional memory). It then acts as a small loader: it copies `.rodata` and `.data` from where the boot sector loaded them (right after `.text`) to their run addresses, and clears `.bss`. Then it calls `stage2_main(boot_drive)` (`Src/cpp/stage2/stage2_main.cpp`, boot drive from `DL`). That initialises VGA, calls `qos::idt::init()` and `qos::cpuid::detect()`, prints the test lines and runs the disk and file system tests. Finally it loads the file `QKernel` to `0x100000` and jumps there with `EAX` = pointer to a `qos::BootInfo` (`qos/boot_info.h`: magic, size, boot drive, VGA cursor and colour, and the physical memory map; it lives in stage 2's `.bss`). Just before the jump, stage 2 reads the memory map with BIOS `INT 15h, EAX=E820h` (one 20-byte range per call: 64-bit base, 64-bit length, 32-bit type; up to 32 ranges), letting the BIOS write straight into `BootInfo::memory_map`. If anything fails, it prints why and returns, and the CPU halts in stage 2's `END`.
4. QKernel starts at `_start` in `qkernel.asm` (at `0x100000`): it sets ESP to `0x9FC00` (stage 2's stack is no longer needed), clears its `.bss` and calls `kernel_main(const BootInfo *)` (`Src/cpp/kernel/kernel_main.cpp`). That copies the boot info, continues the screen where stage 2 stopped, installs its own IDT, prints that it runs, and turns paging on (`qos::paging::init()`). QKernel is linked to run where it's loaded (`Src/Root/qkernel.ld`), so nothing is copied. `qkernel.ld` gives it three page-aligned segments: code (`.text`, R+X), read-only data (`.rodata`, R) and data (`.data` + `.bss`, R+W). The padding up to each page boundary is part of the file, which is why QKernel is about 8KB. Interrupts stay disabled: the PIC has not been remapped, so IRQ 0–7 would arrive on vectors 8–15 and look like exceptions.

GDT selectors (deliberately not a flat model):
- `0x08`: 32-bit code, base 0, 4GB, execute-only.
- `0x10`: stack. 32-bit (B=1) expand-down, base 0, limit `0x8FFFF` (G=1), so valid offsets are `0x90000`–`0xFFFFFFFF`. In an expand-down segment the limit is the highest *invalid* offset, so a stack overflow below `0x90000` raises `#SS` (which still triple-faults). The base is 0 so that C++ pointers to locals, which are read through DS, work.
- `0x18`: read/write data, DPL 3, base `0x90000`.
- `0x20`: read/write data, base 0, 4GB. Kernel data has to use a base-0 segment because the linker places everything at linear addresses.
- `0x28` / `0x30`: 16-bit code / data, base 0, limit 64KB. Only `bios_interrupt` uses them, on its way back to real mode.

Stage 2 sections (`Src/Root/corestg2.ld`):
- `.text` (with `.entry` first) runs at `0x0A00`, where it is loaded.
- `.rodata` runs at `0x2000` and `.data` right after it. Both are stored right after `.text` in the image. Their load addresses are explicit (`AT(...)`): without that, `ld` aligns the load address of `.data` itself, which left a gap the loader didn't expect.
- `.bss` runs at `0x3000` and takes no bytes in the image. `.rodata` + `.data` must stay below 4KB to end before it; `ld` fails with "section .bss VMA ... overlaps section .rodata" otherwise.
- The script defines `__rodata_start`/`_load`/`_size`, `__data_start`/`_load`/`_size` and `__bss_start`/`__bss_end` for the loader in `corestg2.asm`, and discards `.note.*`, `.comment` and `.eh_frame`. Any section it doesn't place (e.g. `.init_array` from a global constructor) ends up as an orphan section; check `Output/corestg2.map`.

Memory used at runtime:
- `0x0500`: GDT (`OFFSET_GDT`).
- `0x0600`–`0x09FF`: stage 1 (`QCore`); `0x0A00`–`0x11FF`: stage 2 (`QCore2`) as loaded. Don't put tables in that range: the GDT used to live at `0x0C00` and overwrote stage 2.
- `0x2000`: stage 2 `.rodata`, then `.data`.
- `0x3000`: stage 2 `.bss`, including the IDT (a C++ array of 32 gates) and BiosDisk's 9KB read buffer. `OFFSET_IDT` (`0x8000`) in `globals.inc` is no longer used.
- `0x7E00`: root directory buffer used by `LOAD_FILE` in stage 1 (`OFFSET_ROOTBUF`).
- `0x100000`: QKernel: `.text` from `0x100000`, `.rodata` from `0x101000`, `.data` from `0x102000`, then `.bss` with the page directory, the first page table and the 128KB frame usage table (up to about `0x126000`). Physical memory above that is handed out by `qos::frames`. With paging on, only the first 4MB is mapped.
- `0x9FC00` and down: stack (stage 2, then QKernel).

`ADDR_CLIPBOARD` (`0x90000`) is at the bottom of the stack's range; a deep stack would overwrite it. The unused `ADDR_VSCREENS` (`0xE00`), `ADDR_MOUNTS` (`0xF00`) and `ADDR_PROCESSES` (`0x1000`) in `globals.inc`, and `TASKLIST_ADDRESS` (`0x800`) in `taskmng.inc`, point inside QCore. Move them before using them.

Fixed memory addresses live in `Src/include/globals.inc`; see also `Docs/Memory.txt` and `Docs/Boot.txt`.

## Open work

- **Global constructors.** Nothing runs them yet, so global objects must be constant-initialised, and both linker scripts fail the link if `.init_array`/`.ctors` isn't empty (see the C++ notes under Build). To support them:
  - The linker scripts collect `.init_array` (and `.ctors`) into a real output section in the data area, with start/end symbols (`__init_array_start`/`__init_array_end` already exist), and the `ASSERT` goes.
  - The entry code (`corestg2.asm`, `qkernel.asm`) calls every function pointer in that range in order, after `.bss` is cleared (and in stage 2 after `.rodata`/`.data` are copied) and before `stage2_main`/`kernel_main`. These are plain `void ()` functions with the normal C calling convention.
  - Destructors (`.fini_array`, `__cxa_atexit`) can stay unsupported: neither program ever exits.
- **Mapping more memory.** `qos::paging::map`/`unmap` exist, but only the first 4MB is mapped by default. Still to decide: map all usable RAM 1:1, or only what's needed, and where (a heap for the kernel, program address spaces). Freeing page tables that become empty isn't done.
- **Reporting stack overflows (double fault on its own stack).** A kernel stack overflow hits the guard page (`#PF`), but delivering that exception needs the same stack, so it becomes `#DF` and then a triple fault (reset). The fix is a task gate for vector 8 in the IDT, pointing to a TSS with its own stack, so `#DF` runs on a known-good stack and can print the line. Ring 3 will need a TSS anyway (the kernel stack to switch to on interrupts).

## Code conventions

NASM (`Src/include/*.inc`):
- Pulled in with `%include` and assembled inline into each part. The flat-binary parts aren't linked, so each carries its own copy of the routines it uses. Boot-sector size (510 bytes) is the tightest limit.
- Headers have `%ifndef _X_INC_` include guards. `display.inc` only emits routines when the caller defines `_USE_PRINT_` and/or `_USE_SHOWHEX_` before including it; it prints through BIOS `INT 10h` and only works in real mode (stage 1).
- `globals.inc` emits data (`ADDR_*` dwords). Where it is included decides where those bytes land.
- Routines follow a `NAME:` / `NAME_BEGIN:` / `NAME_END:` label pattern and save and restore the registers they use. `PRINT`/`PRINTLN` take a null-terminated string in `SI`. `LOAD_SECTOR` (`drive.inc`) wraps BIOS `INT 13h` AH=02 (CHS addressing). It takes the drive in `DL`, the head in `DH`, the cylinder in `CH`, the sector in `CL`, the count in `AL` and the destination in `DS:DI`, and retries up to 3 times.
- `idt.inc` and `bios.inc` are the NASM includes in stage 2; they are ELF-only (`GLOBAL`/`EXTERN`).

C++ (`Src/cpp/`):
- Hardware memory is accessed the way lefticus/6502-cpp does it: `qos::memory_loc<T>(addr)` returns a `volatile T&`, with `qos::peek<T>(addr)` and `qos::poke<T>(addr, v)` on top (`qos/memory.h`, default `T` is `std::uint8_t`). Port I/O goes through `qos::outb`/`qos::inb` (`qos/io.h`, inline asm). Helpers, constants, types and variables used by only one file go into a named namespace `qos::<module>::detail` (e.g. `qos::frames::detail::FrameUsage`), with `using namespace qos::<module>::detail;` after it in that `.cpp`, rather than an anonymous namespace. These names have external linkage, so they must be unique within a program (one `detail` namespace per file). g++ also keeps an out-of-line copy of each such function even where it inlines it; `--gc-sections` removes those copies when nothing calls them.
- VGA text output (`vga.cpp`, `qos/vga.h`): `vga_init`, `vga_putchar`, `vga_print`/`vga_println` (`const char*` and `std::string_view`), `vga_printhex(value, digits)`, `vga_scroll`, `vga_set_hwcursor`. State is `vga_cursor` (cell index, `.bss`) and `vga_attr` (colour, `.data`). It writes straight to `0xB8000`.
- IDT (`idt.cpp`, `qos/idt.h`): `qos::idt::init()` builds one 32-bit interrupt gate per exception 0–31 in a `.bss` array and loads it with `lidt` (inline asm). The gates point at the stubs in `Src/include/idt.inc`: stub N is at `ISR_STUBS + N*ISR_STUB_SIZE` (9 bytes, padded; the constant is duplicated in `idt.inc` and `idt.cpp`). A stub pushes a dummy error code where the CPU pushes none, then the vector, and jumps to `ISR_COMMON`. That reloads DS/ES and calls the C++ `isr_handler(const Frame *)` with `ESP` as the frame pointer (vector, error, EIP, CS, EFLAGS). The handler prints the white-on-red line and halts. A fault on the stack itself still triple-faults, because the handler needs a working stack.
- BIOS calls from protected mode: `bios_interrupt(number, qos::bios::Regs *)` (`Src/include/bios.inc`, `qos/bios.h`). It switches to real mode (via the 16-bit segments `0x28`/`0x30`), loads EAX..EBP, DS and ES from the struct, runs `INT number` with interrupts enabled, stores the registers and EFLAGS back, and returns to protected mode with the caller's segments, stack, IDT and interrupt flag. The `INT` operand is patched at run time, so any interrupt works. Requirements: its code and data are below 64KB; ESP is within `0x90000`–`0x9FFFF` (real mode uses `SS = 0x9000` with the same linear stack); the interrupt table at 0, the BIOS data area and the PIC's BIOS mapping are intact. Buffers passed to the BIOS must be below 1MB; in stage 2 everything is below 64KB, so segment 0 works.
- Block devices: `qos::BlockDevice` (`qos/block_device.h`) is the interface for anything that reads 512-byte blocks by LBA: `block_size()`, `block_count()`, `read(lba, count, buffer)`. It has no virtual destructor, because nothing is deleted through it. The first implementation is `qos::BiosDisk` (`bios_disk.cpp`, `qos/bios_disk.h`). `probe()` asks INT 13h AH=08h for the geometry, and `read()` converts LBA to CHS and reads with AH=02h through an 18-sector buffer in `.bss`, at most one track per call, with 3 retries and a reset in between. Protected-mode drivers and other disk formats are meant to come later behind these interfaces, so code above them shouldn't depend on the BIOS or the QOS format.
- File systems: `qos::FileSystem` (`qos/file_system.h`) has `open(path, File &)` and `read(file, buffer)`, which reads the whole file. Paths are `"name"` or `"directory/name"`. `File` holds the size in bytes plus `location`/`length`, whose meaning belongs to the file system. The first implementation is `qos::QosFs` (`qos_fs.cpp`, `qos/qos_fs.h`), which works on any `BlockDevice` and uses the structs from `qos/fs.h`. It looks names up in the root file table or through the VDIR table, ignores attributes, and reads the last partial block through its own buffer so nothing is written past `size`. The QOS format's 16-bit size field limits files to 65535 bytes.
- `memcpy`/`memmove`/`memset`/`memcmp`/`memchr` (`memory.cpp`, declared in `qos/memory.h` next to `peek`/`poke`) use the plain C calling convention, because g++ and the freestanding headers call them themselves (e.g. `std::string_view::find` uses `memchr`). They are written with `rep movsb`/`rep stosb` so that g++ can't turn their loops back into calls to themselves.
- Paging (QKernel, `Src/cpp/kernel/paging.cpp`, `qos/paging.h`): classic 32-bit paging (4KB pages, no PAE yet). `init()` fills one page directory and one page table (both page-aligned arrays in QKernel's `.bss`) so the first 4MB is mapped 1:1 (linear = physical), loads `CR3` and sets `CR0.PG` and `CR0.WP`. Pages holding QKernel's `.text`/`.rodata` (`__text_start`..`__rodata_end`, from `qos/kernel_layout.h`) are present but not writable; everything else is writable. Without `CR0.WP`, ring 0 ignores the writable bit (a write to a read-only page simply succeeds); with it, such a write gives `#PF` with error code 3. Everything at or above 4MB is not present. `map(page, frame, flags)` / `unmap(page)` / `translate(address, physical)` change and inspect mappings at run time. `map` creates missing page tables with frames from `qos::frames` and zeroes them. Tables are edited through the **recursive mapping**: page directory entry 1023 points to the directory itself, so page table *i* is visible at `PAGE_TABLES + i*4096` (`0xFFC00000`) and the directory at `PAGE_DIRECTORY` (`0xFFFFF000`), wherever they are physically; the top 4MB can't be mapped. After a change, `invlpg` drops the TLB entry of the page (and of a new page table's recursive address). `unmap` leaves empty page tables in place. The CPU sets the accessed (`0x20`) and dirty (`0x40`) bits in entries itself. A page fault prints `CR2` (the address) on the exception line; the error code says not present (bit 0 = 0) or protection (1), read or write (bit 1), kernel or user (bit 2).
- Physical memory (QKernel, `Src/cpp/kernel/frames.cpp`, `qos/frames.h`): `qos::frames` hands out 4KB frames of physical memory. A table of bits in `.bss` (`FrameUsage`, 128KB, one bit per frame of the 4GB address space, 1 = in use) is built from the BIOS memory map: frames entirely inside usable ranges are free, then everything below 1MB and QKernel itself (`__text_start`..`__bss_end`, including page tables and that table) are marked in use. `allocate()` returns the lowest free frame's address (0 if none; frame 0 is never free), `free(address)` gives one back, `free_count()`/`total_count()` report. It only hands out addresses: memory above what paging maps (4MB so far) can't be touched until it is mapped.
- Stacks (QKernel, `Src/cpp/kernel/stacks.cpp`, `qos/stacks.h`): `qos::stacks::allocate(pages, stack)` takes frames from `qos::frames` and maps them in the stack area (`0xE0000000`..`0xF0000000`), one slot per stack: an unmapped guard page, then the pages. `Stack` has `bottom`, `top` (the initial ESP) and `pages`. `free(stack)` unmaps the pages and returns their frames; the address space isn't reused yet (slots are handed out in order). `call_on_stack(top, function)` runs a function with ESP = top and switches back. An overflow hits the guard page (`#PF` with CR2 in it), but the CPU then can't push the exception frame on the full stack (`#DF`, then a triple fault and reset), so it can't be reported yet. The physical frames of a stack need not be contiguous.
- CPUID (`cpuid.cpp`, `qos/cpuid.h`): `qos::cpuid::detect()` returns a `Features` struct with the leaf 1 and leaf `0x80000001` words; test bits with `has(EDX_PAE)` / `has_ext(EXT_EDX_NX)`. It uses GCC's freestanding `<cpuid.h>` (`__get_cpuid_max`, which also checks that CPUID exists via EFLAGS.ID, and `__cpuid`). `MSR_EFER`/`EFER_NXE` are there for turning on NX.
