# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Overview

QOS is a hobby x86 operating system (c. 2004), originally written entirely in NASM assembly. It boots from a 1.44MB floppy image, loads a kernel ("QCore") using its own simple filesystem, enables A20, sets up a GDT and switches to 32-bit protected mode. Stage 2 of QCore is now mostly freestanding C++: it installs an IDT, detects CPU features and prints to the VGA text screen. Some comments and strings are in Dutch.

## Build

Build with `./compile.sh`. It writes `Output/qos.img` and `Output/floppy.img` (the same image padded to 1.44MB for QEMU), stops at the first error, and prints the stage 2 size. `Output/` is generated and not checked in. `./clean.sh` removes `Output/` (and nothing else).

Tools (override with `NASM=...`, `CXX=...`, `LD=...`, `OBJCOPY=...`, `OBJDUMP=...`):
- `nasm` is not on `PATH` on this machine. The default is `/opt/compiler-explorer/nasm-2.16.01/bin/nasm`; other versions are in `/opt/compiler-explorer/nasm-*`.
- `g++` is gcc 14.2 from `/opt/compiler-explorer/gcc-14.2.0`. `ld`, `objcopy` and `objdump` come from the system binutils.

How the image is put together:
- **Everything except stage 2** is assembled by NASM as flat binaries (`.prt`). The parts are concatenated **in a fixed order** into the image. That order is the on-disk sector layout, so it matters.
- **Stage 2** is linked. Every `Src/cpp/*.cpp` is compiled to an ELF object (`Output/obj/`), and `Src/Root/corestg2.asm` is assembled with `nasm -f elf32`. `ld -T Src/Root/corestg2.ld` links them (`Output/corestg2.elf`, link map `Output/corestg2.map`), `objcopy -O binary` makes the flat part, and `objdump -d -C` writes a disassembly to `Output/corestg2.lst`. Only the objects built in this run are linked, so stale objects in `Output/obj/` are harmless.

`compile.bat` (Windows) is still the 2004 version and can no longer build stage 2.

There are no tests and no linter.

### C++ code

- Flags live in `tools/cxxflags.sh` (shared by `compile.sh` and `tools/cpp2asm.sh`): `-m32 -march=i386 -O3 -ffreestanding -std=c++26`, no exceptions/RTTI/stack protector, plus:
  - `-masm=intel`: inline asm in the headers is written in Intel syntax.
  - `-mpreferred-stack-boundary=2`: nothing keeps the QOS stack 16-byte aligned.
  - `-fvisibility=hidden`: symbols are internal unless marked `QOS_EXPORT`, which marks the interface NASM code may use (like a PE export table).
  - `--param=min-pagesize=0`: otherwise GCC warns about pointers to low addresses (BIOS data area, IVT).
- Stage 2 may use at most 11 sectors (5632 bytes); `compile.sh` prints its size and fails above that. When it was measured, `-Os` gave 1693 bytes, `-O3` 1901 and `-O2` 2425.
- Nothing comes from a C or C++ runtime. GCC's header-only freestanding standard headers (`<cstdint>`, `<array>`, `<string_view>`, `<cpuid.h>`, ...) can be used. `memcpy`/`memset` don't exist; g++ may emit calls to them for struct copies or loops, which would fail at link time.
- Headers live in `Src/cpp/include/qos/` (include as `"qos/qos.h"`).
- Calling convention: functions NASM calls are `QOS_C_CALL` (`extern "C"`, `QOS_EXPORT` and GCC's `regparm(3)`; `QOS_CALL` is the same without `extern "C"` and export). Arguments arrive in `EAX`, `EDX`, `ECX`, the result is returned in `EAX`, and `EAX`/`ECX`/`EDX` may be overwritten. A `std::string_view` argument arrives as length in `EAX` and pointer in `EDX`. Without `extern "C"`, names are mangled (e.g. `square(int)` becomes `_Z6squarei`).
- C++ code assumes DS and SS have the same base. That holds (both 0); keep it that way.
- `QOS_ASM_COMMENT("text")` emits `; text` into generated assembly (only visible through `cpp2asm.sh`).

Reading the generated code:
- `Output/corestg2.lst` and `objdump -d -M intel -C Output/corestg2.elf` show the linked code with resolved addresses and demangled names; `nm -n Output/corestg2.elf` lists every symbol.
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
  Expected output: "Loading QOS v0.1", "Loading QCore...", "QCore v0.1", "Loading QCore2...", the 386/CPUID vendor lines, "Setting A20 line..." (all printed through the BIOS in real mode by stage 1), then from `kmain` in protected mode: "Test, test", "PAE: yes  NX: no", "square(7) = 0x00000031" and "square_ptr(9, &local) = 0x00000051". The last two call the test functions in `Src/cpp/square.cpp`; the second writes through a pointer to a local variable of `kmain`. NX shows "yes" with `-cpu host`; QEMU's default `qemu32` model has no NX, and `-cpu 486` / `-cpu pentium` have no PAE either. After that the CPU halts in the `END` loop of `corestg2.asm`. A CPU exception instead prints a white-on-red `EXCEPTION <vector> <name>  ERR <code>  AT <cs>:<eip>` line and halts; look up the address in `Output/corestg2.lst`.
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
| 8– | `Src/Root/corestg2.asm` + `Src/cpp/*.cpp` | File `QCore2`: stage 2, linked at `0x0A00` (`.text`, `.rodata`, `.data`; padded to whole sectors by `compile.sh`, at most 11) |

The NASM parts pad themselves with `times N-($-$$) db 0`; if code grows past its padding, NASM fails with a negative `times` count. When a part changes size, update the sector numbers and spans that depend on it in `root.asm` (file entries: 12-byte name, attribute byte, start-sector word, span byte, offset word, size word) and in `vdir.asm`.

The root table has one entry per stage:
- `QCore` (`SEC1`/`SSP1`/`LEN1`, hand-written): sector 6, 2 sectors, 1024 bytes.
- `QCore2` (`SEC3`/`SSP3`/`LEN3`) is generated. `compile.sh` builds stage 2 first, pads it to whole sectors, and assembles `root.asm` with `-DQCORE2_SECTOR=8 -DQCORE2_SECTORS=<n> -DQCORE2_SIZE=<bytes>`. Without those defines `root.asm` fails with an `%error`.
- The `LNK_BootSct_` entry is left over from 2004 and unused.

Both stages are read with a single BIOS call on cylinder 0, head 0 (CHS sector = the entry's start sector), so each file must lie within sectors 1–18. For `QCore2` (sector 8 on) that means at most 11 sectors. It is loaded at `0x0A00`, and its `.rodata`/`.data` are copied to `0x2000`, so 11 sectors is also the most that fits in memory; `compile.sh` enforces it. `.rodata` + `.data` must also stay below 4KB, so they end before `.bss` at `0x3000`; `ld` reports an overlap if not. Stage 1 has about 100 bytes free.

The filesystem format is described in `Docs/FileSys.txt`. Limits: 26 directories (25 in the VDIR table plus root), 25 files per directory, 255 sectors per file.

The on-disk structures are defined twice, kept in sync by hand: `Src/include/fs.inc` (NASM `struc`s `FS_VDIR`, `FS_DIR_ENTRY`, `FS_FILE_TABLE`, `FS_FILE_ENTRY`, plus the `FS_FILE`/`FS_DIR` macros that `root.asm` and `vdir.asm` use to write entries) and `Src/cpp/include/qos/fs.h` (packed structs in `qos::fs`, with `static_assert`s on sizes and offsets). `fs.inc` only defines symbols, so it can be included anywhere, including the boot sector. `boot.asm` and `file.inc` use its offsets (`FS_FILE_ENTRY.sector`, `FS_FILE_ENTRY_size`, ...). File entries (20 bytes): 12-byte name, attribute, start sector, span, offset, size in bytes. Directory entries in the VDIR table (20 bytes): 14-byte name, file table sector, 4 option bytes. Both tables have a 12-byte header (count, 11 unused bytes). When the code and `Docs/FileSys.txt` disagree, the code is right and the doc gets updated. attribute `FS_ATTR_CORE` (`0xFF`) marks the files the loaders accept.

## Boot flow

1. `boot.asm` puts the stack at `0x9000:0000` and reads sector 3 (the root table) to `0000:0600`. It searches the table for a 12-byte name `QCore` with attribute `0xFF`, loads that entry's sectors (stage 1 only) to `0000:0600` and jumps there, with the boot drive in `DL`.
2. `corefile.asm` saves the boot drive, prints the kernel ID, and loads the file `QCore2` (stage 2) to `OFFSET_STAGE2` (`0x0A00`) with `LOAD_FILE` (`Src/include/file.inc`). That re-reads the root table to `OFFSET_ROOTBUF` (`0x7E00`), searches it by name and attribute, and reads the file's sectors; if it fails, stage 1 prints "QCore2 not found or unreadable" and halts. Then it reads CMOS, detects a 386 and prints the CPUID vendor string, and enables A20. It copies the GDT from `coregdt.inc` to `OFFSET_GDT` (`0x0500`). It then patches the operand of the far `JMP` at `GDT_INSTALL_END` at runtime to `0x0008:OFFSET_STAGE2`, sets CR0.PE and jumps. Paging is never enabled.
3. Stage 2 starts at `_start` in `corestg2.asm` (the linker script puts its `.entry` section first, at `0x0A00`). It loads DS, ES, FS and GS with the flat data selector `0x20`, SS with the stack selector `0x10`, and sets ESP to `0x9FC00` (just below the BIOS's extended data area at the top of conventional memory). It then acts as a small loader: it copies `.rodata` and `.data` from where the boot sector loaded them (right after `.text`) to their run addresses, and clears `.bss`. Then it calls `kmain` (`Src/cpp/kmain.cpp`) and halts. `kmain` initialises VGA, calls `qos::idt::init()` and `qos::cpuid::detect()`, and prints the test lines. Interrupts stay disabled: the PIC has not been remapped, so IRQ 0–7 would arrive on vectors 8–15 and look like exceptions.

GDT selectors (deliberately not a flat model):
- `0x08`: 32-bit code, base 0, 4GB, execute-only.
- `0x10`: stack. 32-bit (B=1) expand-down, base 0, limit `0x8FFFF` (G=1), so valid offsets are `0x90000`–`0xFFFFFFFF`. In an expand-down segment the limit is the highest *invalid* offset, so a stack overflow below `0x90000` raises `#SS` (which still triple-faults). The base is 0 so that C++ pointers to locals, which are read through DS, work.
- `0x18`: read/write data, DPL 3, base `0x90000`.
- `0x20`: read/write data, base 0, 4GB. Kernel data has to use a base-0 segment because the linker places everything at linear addresses.

Stage 2 sections (`Src/Root/corestg2.ld`):
- `.text` (with `.entry` first) runs at `0x0A00`, where it is loaded.
- `.rodata` runs at `0x2000` and `.data` right after it. Both are stored right after `.text` in the image. Their load addresses are explicit (`AT(...)`): without that, `ld` aligns the load address of `.data` itself, which left a gap the loader didn't expect.
- `.bss` runs at `0x3000` and takes no bytes in the image. `.rodata` + `.data` must stay below 4KB to end before it; `ld` fails with "section .bss VMA ... overlaps section .rodata" otherwise.
- The script defines `__rodata_start`/`_load`/`_size`, `__data_start`/`_load`/`_size` and `__bss_start`/`__bss_end` for the loader in `corestg2.asm`, and discards `.note.*`, `.comment` and `.eh_frame`. Any section it doesn't place (e.g. `.init_array` from a global constructor) ends up as an orphan section; check `Output/corestg2.map`.

Memory used at runtime:
- `0x0500`: GDT (`OFFSET_GDT`).
- `0x0600`–`0x09FF`: stage 1 (`QCore`); `0x0A00`–`0x11FF`: stage 2 (`QCore2`) as loaded. Don't put tables in that range: the GDT used to live at `0x0C00` and overwrote stage 2.
- `0x2000`: stage 2 `.rodata`, then `.data`.
- `0x3000`: stage 2 `.bss`, including the IDT (a C++ array of 32 gates). `OFFSET_IDT` (`0x8000`) in `globals.inc` is no longer used.
- `0x7E00`: root directory buffer used by `LOAD_FILE` in stage 1 (`OFFSET_ROOTBUF`).
- `0x9FC00` and down: stack.

`ADDR_CLIPBOARD` (`0x90000`) is at the bottom of the stack's range; a deep stack would overwrite it. The unused `ADDR_VSCREENS` (`0xE00`), `ADDR_MOUNTS` (`0xF00`) and `ADDR_PROCESSES` (`0x1000`) in `globals.inc`, and `TASKLIST_ADDRESS` (`0x800`) in `taskmng.inc`, point inside QCore. Move them before using them.

Fixed memory addresses live in `Src/include/globals.inc`; see also `Docs/Memory.txt` and `Docs/Boot.txt`.

## Code conventions

NASM (`Src/include/*.inc`):
- Pulled in with `%include` and assembled inline into each part. The flat-binary parts aren't linked, so each carries its own copy of the routines it uses. Boot-sector size (510 bytes) is the tightest limit.
- Headers have `%ifndef _X_INC_` include guards. `display.inc` only emits routines when the caller defines `_USE_PRINT_` and/or `_USE_SHOWHEX_` before including it; it prints through BIOS `INT 10h` and only works in real mode (stage 1).
- `globals.inc` emits data (`ADDR_*` dwords). Where it is included decides where those bytes land.
- Routines follow a `NAME:` / `NAME_BEGIN:` / `NAME_END:` label pattern and save and restore the registers they use. `PRINT`/`PRINTLN` take a null-terminated string in `SI`. `LOAD_SECTOR` (`drive.inc`) wraps BIOS `INT 13h` AH=02 (CHS addressing). It takes the drive in `DL`, the head in `DH`, the cylinder in `CH`, the sector in `CL`, the count in `AL` and the destination in `DS:DI`, and retries up to 3 times.
- `idt.inc` is the only NASM include in stage 2 and is ELF-only (`GLOBAL ISR_STUBS`, `EXTERN isr_handler`).

C++ (`Src/cpp/`):
- Hardware memory is accessed the way lefticus/6502-cpp does it: `qos::memory_loc<T>(addr)` returns a `volatile T&`, with `qos::peek<T>(addr)` and `qos::poke<T>(addr, v)` on top (`qos/memory.h`, default `T` is `std::uint8_t`). Port I/O goes through `qos::outb`/`qos::inb` (`qos/io.h`, inline asm). Constants are `constexpr` in an anonymous namespace.
- VGA text output (`vga.cpp`, `qos/vga.h`): `vga_init`, `vga_putchar`, `vga_print`/`vga_println` (`const char*` and `std::string_view`), `vga_printhex(value, digits)`, `vga_scroll`, `vga_set_hwcursor`. State is `vga_cursor` (cell index, `.bss`) and `vga_attr` (colour, `.data`). It writes straight to `0xB8000`.
- IDT (`idt.cpp`, `qos/idt.h`): `qos::idt::init()` builds one 32-bit interrupt gate per exception 0–31 in a `.bss` array and loads it with `lidt` (inline asm). The gates point at the stubs in `Src/include/idt.inc`: stub N is at `ISR_STUBS + N*ISR_STUB_SIZE` (9 bytes, padded; the constant is duplicated in `idt.inc` and `idt.cpp`). A stub pushes a dummy error code where the CPU pushes none, then the vector, and jumps to `ISR_COMMON`. That reloads DS/ES and calls the C++ `isr_handler(const Frame *)` with `ESP` as the frame pointer (vector, error, EIP, CS, EFLAGS). The handler prints the white-on-red line and halts. A fault on the stack itself still triple-faults, because the handler needs a working stack.
- CPUID (`cpuid.cpp`, `qos/cpuid.h`): `qos::cpuid::detect()` returns a `Features` struct with the leaf 1 and leaf `0x80000001` words; test bits with `has(EDX_PAE)` / `has_ext(EXT_EDX_NX)`. It uses GCC's freestanding `<cpuid.h>` (`__get_cpuid_max`, which also checks that CPUID exists via EFLAGS.ID, and `__cpuid`). `MSR_EFER`/`EFER_NXE` are there for turning on NX.
