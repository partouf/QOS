# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Overview

QOS is a hobby x86 operating system (c. 2004) written entirely in NASM assembly. It boots from a 1.44MB floppy image, loads a kernel ("QCore") using its own simple filesystem, enables A20, sets up a GDT and switches to 32-bit protected mode. A small stage 2 then installs an IDT and detects CPU features. Some comments and strings are in Dutch.

## Build

Requires `nasm`. It is not on `PATH` on this machine; use one of the Compiler Explorer installs, e.g. `/opt/compiler-explorer/nasm-2.16.01/bin/nasm` (other versions are in `/opt/compiler-explorer/nasm-*`). `Output/` is generated and not checked in.

Each source file is assembled separately as a flat binary (`.prt`), and the parts are concatenated **in a fixed order** into `Output/qos.img`. That order is the on-disk sector layout, so it matters.

Build with `./compile.sh`. It runs `tools/cpp2asm.sh`, assembles every part (`-iSrc/include/`, plus `-iOutput/asm/` for stage 2), writes `Output/qos.img`, and writes `Output/floppy.img` (the same image padded to 1.44MB for QEMU). It stops at the first error. Override tools with `NASM=...` / `CXX=...`.

`compile.bat` (Windows) is still the 2004 version. It does not build the C++ code or pass `-iOutput/asm/`, so it can no longer build stage 2.

`tools/cpp2asm.sh [file.cpp ...]` compiles C++ (default: `Src/cpp/*.cpp`) with `g++ -S -m32 -O3 -ffreestanding` (gcc 14, C++26). Watch the stage 2 size that `compile.sh` prints: measured with the current code, `-Os` gives 1693 bytes, `-O3` 1901 and `-O2` 2425 (too big). `-mpreferred-stack-boundary=2` because nothing keeps the QOS stack 16-byte aligned. Nothing is linked, but GCC's header-only freestanding standard headers (`<cstdint>`, `<array>`, `<string_view>`, ...) can be used. It writes the raw compiler output to `Output/asm/<name>.raw.s` and the filtered version (see `asmfilter.sh` below) to `Output/asm/<name>.s`. `corestg2.asm` `%include`s the filtered files. Headers live in `Src/cpp/include/qos/` (include as `"qos/qos.h"`). Code is compiled with `-fvisibility=hidden`: symbols are internal to the C++ code unless exported with `QOS_EXPORT`, which marks the interface NASM may use, like a PE export table. `QOS_C_CALL` exports. Hidden symbols are still callable from other C++ files (the filter drops `.hidden`). Mark functions that NASM calls `QOS_C_CALL` (`extern "C"`, `QOS_EXPORT` and GCC's `regparm(3)`; `QOS_CALL` is the same without `extern "C"`): arguments arrive in `EAX`, `EDX`, `ECX`, the result is returned in `EAX`, and `EAX`/`ECX`/`EDX` may be overwritten. Without `extern "C"`, g++ mangles names (e.g. `square(int)` becomes `_Z6squarei`). `QOS_ASM_COMMENT("text")` emits `; text` into the generated `.s`, both at file scope and inside functions. C++ code assumes DS and SS have the same base. That holds now (both 0); keep it that way.

`tools/asmfilter.sh [file.s]` (or input on stdin; `cpp2asm.sh` calls it automatically) turns g++ output into NASM source that can be `%include`d into a flat image. The header comment of the script lists every rule. In short:
- It drops ELF and debug bookkeeping (`.file`, `.type`, `.size`, `.cfi_*`, `#APP` markers, ...).
- Sections become NASM `SECTION .text` / `.rodata` / `.data` / `.bss` (`.text.*`, `.rodata.*` and so on are merged into these; any other section name, e.g. `.init_array`, is an error). Each generated file starts and ends in `.text`. In `.bss`, `.zero`/`.comm`/`.align` become `RESB`/`ALIGNB`.
- Memory operands: `SIZE PTR x` → `SIZE [x]`, `sym[idx]` → `[sym+idx]`, `OFFSET FLAT:x` → `x`, `[ds:x]` → `[x]`.
- Data: `.string`/`.ascii` → ``DB `...` `` (GAS escapes work unchanged in NASM backquote strings), `.byte`/`.value`/`.long`/`.quad` → `DB`/`DW`/`DD`/`DQ`, `.zero` → `TIMES n DB 0`, `.align` → `ALIGN n, DB 0`, `.p2align N` → `ALIGN 2^N`.
- Every label defined in the file but not `.globl` gets the file name as prefix (`.L8` → `vga_L8`, `CSWTCH.2` → `vga_CSWTCH.2`, `_ZL3buf` → `vga__ZL3buf`). All generated files share one NASM namespace, so file-local names (branch targets, string literals, `static` and anonymous-namespace symbols, switch lookup tables) would otherwise clash. NASM would also make `.L` labels local to the previous label, while g++ refers to them across functions.
- So C++ can use string literals, initialised and zero-initialised globals, `static`/`const` tables and `switch` (both jump tables and lookup tables), all tested at `-Os` and `-O2`.

There are no tests and no linter.

## Running

- Bochs: `qos.bxrc` boots `Output/qos.img` as floppy A. Its `display_library: win32` setting is Windows-only.
- QEMU: boot the padded `Output/floppy.img`. To check without a window, take a screendump through the monitor:
  ```sh
  qemu-system-i386 -drive file=Output/floppy.img,format=raw,if=floppy -boot a
  # headless: add `-display none -monitor stdio`, then type `screendump out.ppm` at the monitor
  ```
  Expected output: "Loading QOS v0.1", "Loading QCore...", "QCore v0.1", the 386/CPUID vendor lines, "Setting A20 line..." (all printed through the BIOS in real mode), then "Test, test", "PAE: yes  NX: no" and "square(7) = 0x00000031" and "square_ptr(9, &local) = 0x00000051" printed by stage 2 in protected mode. All of these lines come from `kmain` (C++). The last two call the test functions in `Src/cpp/square.cpp`; the second writes through a pointer to a local variable of `kmain`. NX shows "yes" with `-cpu host`; QEMU's default `qemu32` model has no NX, and `-cpu 486` / `-cpu pentium` have no PAE either. After that the CPU halts in the `END` loop of `corestg2.asm`. A CPU exception instead prints a white-on-red `EXCEPTION <vector> <name>  ERR <code>  AT <cs>:<eip>` line and halts.
- QEMU's default TCG emulator does **not** enforce segment limits or most descriptor checks, so a broken GDT entry can appear to work. Test GDT and segment changes with `-enable-kvm`, which runs on the real CPU, or in Bochs. `-d int` logging only works under TCG; under KVM, use gdb.
- Debugging: `-no-reboot -d int -D qemu.log` logs exceptions (look for `check_exception`), and in the QEMU monitor `info registers` shows the CPU state. To stop at stage 2's entry, start QEMU with `-S -gdb tcp::1234` and in gdb run `set architecture i386`, `target remote :1234`, `hbreak *0xa00`, `c`.

## Disk image layout (1 sector = 512 bytes)

| Sector | Source | Contents |
|---|---|---|
| 1 | `Src/boot.asm` | Boot sector (`ORG 0x7C00`, ends with `0xAA55`) |
| 2 | `Src/vdir.asm` | VDIR drive table: directory count, volume name, then 18-byte directory records (name, filetable sector, options) |
| 3 | `Src/root.asm` | Root directory file table |
| 4 | `Src/bindir.asm` | `bin` directory file table (empty) |
| 5 | `Src/moddir.asm` | `mods` directory file table (empty) |
| 6–7 | `Src/Root/corefile.asm` | QCore stage 1 (`ORG 0x0600`, padded to 1024 bytes) |
| 8–11 | `Src/Root/corestg2.asm` | QCore stage 2 (`BITS 32`, `ORG 0x0A00`; `.text`, `.rodata`, `.data`; padded to 2048 bytes by `compile.sh`) |

Each part pads itself with `times N-($-$$) db 0`. If code grows past its padding, NASM fails with a negative `times` count. Stage 2 is the exception: it has several sections, and NASM can't size a `times` from section addresses. So `compile.sh` checks that it fits 2048 bytes, fails if not, and pads it. When a part changes size, update the sector numbers and spans that depend on it. These are hand-written in `root.asm` (file entries: 12-byte name, attribute byte, start-sector word, span byte, begin word, length word) and in `vdir.asm`. The QCore entry's span (`SSP1`) and length (`LEN1`) must cover stage 1 + stage 2; currently 6 sectors, 3072 bytes.

The filesystem format is described in `Docs/FileSys.txt`. Limits: 28 directories, 25 files per directory, 255 sectors per file.

## Boot flow

1. `boot.asm` puts the stack at `0x9000:0000` and reads sector 3 (the root table) to `0000:0600`. It searches the table for a 12-byte name `QCore` with attribute `0xFF`, loads that entry's sectors to `0000:0600` and jumps there.
2. `corefile.asm` prints the kernel ID, reads CMOS, detects a 386 and prints the CPUID vendor string, and enables A20. It copies the GDT from `coregdt.inc` to `OFFSET_GDT` (`0x0500`). It then patches the operand of the far `JMP` at `GDT_INSTALL_END` at runtime to `0x0008:0x0A00`, sets CR0.PE and jumps. Paging is never enabled.
3. `corestg2.asm` (`BITS 32`, `ORG 0x0A00`) loads DS, ES, FS and GS with the flat data selector `0x20`. It loads SS with the stack selector `0x10` and sets ESP to `0x9FC00`, just below the BIOS's extended data area at the top of conventional memory. It then acts as a small loader: it copies `.rodata` and `.data` from where the boot sector loaded them (right after `.text`) to their own addresses (`DATA_ADDR`, `0x2000`), and clears `.bss` (`BSS_ADDR`, `0x3000`). Only after that does it `CALL kmain` (`Src/cpp/kmain.cpp`) and then halt. `kmain` initialises VGA, calls `IDT_INITIALISE` (still NASM, declared in `qos/idt.h`) and `qos::cpuid::detect()`, and prints the test lines. Interrupts stay disabled: the PIC has not been remapped, so IRQ 0–7 would arrive on vectors 8–15 and look like exceptions.

GDT selectors (deliberately not a flat model):
- `0x08`: 32-bit code, base 0, 4GB, execute-only.
- `0x10`: stack. 32-bit (B=1) expand-down, base 0, limit `0x8FFFF` (G=1), so valid offsets are `0x90000`–`0xFFFFFFFF`. In an expand-down segment the limit is the highest *invalid* offset, so a stack overflow below `0x90000` raises `#SS` (which still triple-faults). The base is 0 so that C++ pointers to locals, which are read through DS, work.
- `0x18`: read/write data, DPL 3, base `0x90000`.
- `0x20`: read/write data, base 0, 4GB. Kernel data has to use a base-0 segment because labels are linear addresses (`ORG`).

`ADDR_CLIPBOARD` (`0x90000`) is at the bottom of the stack's range; a deep stack would overwrite it.

Memory used at runtime:
- `0x0500`: GDT (`OFFSET_GDT`).
- `0x0600`–`0x11FF`: QCore. The boot loader loads all 6 sectors as one block, so stage 2 is at `0x0A00`–`0x11FF`. Don't put tables in that range: the GDT used to live at `0x0C00` and overwrote stage 2.
- `0x2000`: stage 2 `.rodata`, then `.data` (copied there at startup; together at most 2048 bytes, because they come from the image).
- `0x3000`: stage 2 `.bss` (cleared at startup, not stored in the image).
- `0x8000`: IDT (`OFFSET_IDT`), 32 gates in use, room for 256.
- `0x9FC00` and down: stack.

Stage 2 sections are declared at the top of `corestg2.asm` (NASM `bin` multi-section: `follows=` sets the order on disk, `vstart=` the address labels are computed for; a `nobits` section only accepts `start=`). The loader uses NASM's `section..rodata.start` / `section..data.start` symbols (two dots, because the section names start with one) and boundary labels (`RODATA_BEGIN`/`_END` and so on). NASM code (the entry code, `vga.inc` wrappers, `idt.inc`) is all in `.text` for now, data included; generated C++ uses all four sections. `[map all file]` at the top of a copy of `corestg2.asm` writes a map with each label's load and run address.

The unused `ADDR_VSCREENS` (`0xE00`), `ADDR_MOUNTS` (`0xF00`) and `ADDR_PROCESSES` (`0x1000`) in `globals.inc`, and `TASKLIST_ADDRESS` (`0x800`) in `taskmng.inc`, point inside QCore. Move them before using them.

Fixed memory addresses live in `Src/include/globals.inc`; see also `Docs/Memory.txt` and `Docs/Boot.txt`.

## Include conventions

- Everything in `Src/include/*.inc` is pulled in with `%include` and assembled inline into each part. There is no linking, so every part carries its own copy of the routines it uses. Boot-sector size (510 bytes) is the tightest limit.
- Headers have `%ifndef _X_INC_` include guards. `display.inc` only emits routines when the caller defines `_USE_PRINT_` and/or `_USE_SHOWHEX_` before including it.
- `display.inc` prints through BIOS `INT 10h` and only works in real mode. In protected mode, use `vga.inc` (`VGA_INIT`, `VGA_PRINT`/`VGA_PRINTLN` with the string in `ESI`, `VGA_PUTCHAR` with the char in `AL`, `VGA_PRINTHEX` with the value in `EAX` and the digit count in `ECX`, `VGA_SCROLL`, `VGA_SET_HWCURSOR`). It writes straight to `0xB8000` and needs a flat DS.
- All VGA routines are implemented in C++ (`Src/cpp/vga.cpp`, API in `Src/cpp/include/qos/vga.h`). `vga.inc` keeps the shared data (`VGA_CURSOR`, `VGA_ATTR`, declared `extern "C"` in `vga.h`), `VGA_COLS` for `idt.inc`, and one NASM wrapper per routine. A wrapper moves the NASM register arguments into the `regparm(3)` registers (`EAX`, `EDX`, `ECX`), saves `EAX`/`ECX`/`EDX`, and calls the C++ function, so NASM callers keep the old conventions. `corestg2.asm` `%include`s each generated `.s`. For C++ callers, `vga_print`/`vga_println` also have `std::string_view` overloads. They are plain `QOS_CALL` (mangled names, not callable from NASM), and `regparm(3)` passes the view as length in `EAX` and pointer in `EDX`.
- C++ style: hardware memory is accessed the way lefticus/6502-cpp does it. `qos::memory_loc<T>(addr)` returns a `volatile T&`, with `qos::peek<T>(addr)` and `qos::poke<T>(addr, v)` on top (`qos/memory.h`, default `T` is `std::uint8_t`). Port I/O goes through `qos::outb`/`qos::inb` (`qos/io.h`), which use inline asm in Intel syntax that passes through to NASM unchanged. Constants are `constexpr` in an anonymous namespace. The helpers rely on g++ inlining them away (it does at `-Os`, `-O2` and `-O3`): a template that is not inlined comes out as a COMDAT section, which `asmfilter.sh` does not handle.
- `idt.inc`: one interrupt gate per exception 0–31. Each stub is `ISR_STUB_SIZE` (9) bytes, padded, so gate N points to `ISR_STUBS + N*9`. `ISR_COMMON` reports the exception through `vga.inc` and halts. A fault on the stack itself still triple-faults, because the handler needs a working stack.
- CPUID is C++: `qos::cpuid::detect()` (`Src/cpp/cpuid.cpp`, `qos/cpuid.h`) returns a `Features` struct with the leaf 1 and leaf `0x80000001` words; test bits with `has(EDX_PAE)` / `has_ext(EXT_EDX_NX)`. It uses GCC's freestanding `<cpuid.h>` (`__get_cpuid_max`, which also checks that CPUID exists via EFLAGS.ID, and `__cpuid`); its inline asm works with `-masm=intel`. `MSR_EFER`/`EFER_NXE` are there for turning on NX.
- `globals.inc` emits data (`ADDR_*` dwords). Where it is included decides where those bytes land.
- Routines follow a `NAME:` / `NAME_BEGIN:` / `NAME_END:` label pattern and save and restore the registers they use. `PRINT`/`PRINTLN` take a null-terminated string in `SI`. `LOAD_SECTOR` (`drive.inc`) wraps BIOS `INT 13h` AH=02 (CHS addressing). It takes the drive in `DL`, the head in `DH`, the cylinder in `CH`, the sector in `CL`, the count in `AL` and the destination in `DS:DI`, and retries up to 3 times.
