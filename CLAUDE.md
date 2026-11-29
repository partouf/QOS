# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Overview

QOS is a hobby x86 operating system (c. 2004) written entirely in NASM assembly. It boots from a 1.44MB floppy image, loads a kernel ("QCore") using its own simple filesystem, enables A20, sets up a GDT and switches to 32-bit protected mode. A small stage 2 then installs an IDT and detects CPU features. Some comments and strings are in Dutch.

## Build

Requires `nasm`. It is not on `PATH` on this machine; use one of the Compiler Explorer installs, e.g. `/opt/compiler-explorer/nasm-2.16.01/bin/nasm` (other versions are in `/opt/compiler-explorer/nasm-*`). No `Output/` directory is checked in; create it first.

Each source file is assembled separately as a flat binary (`.prt`), and the parts are concatenated **in a fixed order** into `Output/qos.img`. That order is the on-disk sector layout, so it matters.

`compile.bat` (Windows) is the reference build. `compile.sh` is out of date: it leaves out `-iSrc/include/`, points at `Src/corefile.asm` instead of `Src/Root/corefile.asm`, and does not build or append `corestg2`. A working Linux equivalent:

```sh
NASM=/opt/compiler-explorer/nasm-2.16.01/bin/nasm
mkdir -p Output
tools/cpp2asm.sh            # stage 2 includes the generated Output/asm/*.s
for f in boot vdir root bindir moddir; do $NASM -iSrc/include/ Src/$f.asm -o Output/$f.prt; done
$NASM -iSrc/include/ Src/Root/corefile.asm -o Output/corefile.prt
$NASM -iSrc/include/ -iOutput/asm/ Src/Root/corestg2.asm -o Output/corestg2.prt
cat Output/{boot,vdir,root,bindir,moddir,corefile,corestg2}.prt > Output/qos.img
```

`tools/cpp2asm.sh [file.cpp ...]` compiles C++ (default: `Src/cpp/*.cpp`) with `g++ -S -m32` as freestanding code with no standard library, and writes the raw compiler output to `Output/asm/<name>.raw.s` and the filtered version (see `asmfilter.sh` below) to `Output/asm/<name>.s`. The output is GAS syntax with Intel mnemonics, not NASM, and is not yet linked into the image. Use `extern "C"` for unmangled names (without it, g++ mangles names, e.g. `square(int)` becomes `_Z6squarei`). `QOS_ASM_COMMENT("text")` from `qos.h` emits `; text` into the generated `.s`, both at file scope and inside functions. Mark functions `QOS_CALL` (from `Src/cpp/qos.h`, which is GCC's `regparm(3)`): arguments arrive in `EAX`, `EDX`, `ECX`, the result is returned in `EAX`, and `EAX`/`ECX`/`EDX` may be overwritten. C++ code assumes DS and SS have the same base. That holds now (both 0); keep it that way.

`tools/asmfilter.sh [file.s ...]` (or input on stdin; `cpp2asm.sh` calls it automatically) writes a cleaned-up copy of g++ output to stdout. It removes directives with no meaning for QOS (`.file`, `.ident`, `.intel_syntax`, `.type`, `.size`, `.cfi_*`, `.loc`, `.addrsig*`, the `.note.GNU-stack` section). It then translates to NASM: `.text` and `.globl` are dropped (the plan is to `%include` the result into a flat image), `.p2align N` becomes `ALIGN 2^N`, and `DWORD PTR [..]` becomes `DWORD [..]`. That is enough for `square.s` to assemble under `BITS 32`. Other sections, data directives, `PTR` on bare symbols (`DWORD PTR counter`, which needs brackets added) and `.L` labels are not translated yet. Add new rules to the same file.

There are no tests and no linter.

## Running

- Bochs: `qos.bxrc` boots `Output/qos.img` as floppy A. Its `display_library: win32` setting is Windows-only.
- QEMU: pad the image to floppy size first, then boot it. To check without a window, take a screendump through the monitor:
  ```sh
  cp Output/qos.img Output/floppy.img && truncate -s 1474560 Output/floppy.img
  qemu-system-i386 -drive file=Output/floppy.img,format=raw,if=floppy -boot a
  # headless: add `-display none -monitor stdio`, then type `screendump out.ppm` at the monitor
  ```
  Expected output: "Loading QOS v0.1", "Loading QCore...", "QCore v0.1", the 386/CPUID vendor lines, "Setting A20 line..." (all printed through the BIOS in real mode), then "Test, test", "PAE: yes  NX: no" and "square(7) = 0x00000031" and "square_ptr(9, &local) = 0x00000051" printed by stage 2 in protected mode. The last two lines call the C++ functions in `Src/cpp/square.cpp`; the second writes through a pointer to a stack variable. NX shows "yes" with `-cpu host`; QEMU's default `qemu32` model has no NX. After that the CPU halts in the `END` loop of `corestg2.asm`. A CPU exception instead prints a white-on-red `EXCEPTION <vector> <name>  ERR <code>  AT <cs>:<eip>` line and halts.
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
| 8–11 | `Src/Root/corestg2.asm` | QCore stage 2 (`BITS 32`, `ORG 0x0A00`, padded to 2048 bytes) |

Each part pads itself with `times N-($-$$) db 0`. If code grows past its padding, NASM fails with a negative `times` count. When a part changes size, update the sector numbers and spans that depend on it. These are hand-written in `root.asm` (file entries: 12-byte name, attribute byte, start-sector word, span byte, begin word, length word) and in `vdir.asm`. The QCore entry's span (`SSP1`) and length (`LEN1`) must cover stage 1 + stage 2; currently 6 sectors, 3072 bytes.

The filesystem format is described in `Docs/FileSys.txt`. Limits: 28 directories, 25 files per directory, 255 sectors per file.

## Boot flow

1. `boot.asm` puts the stack at `0x9000:0000` and reads sector 3 (the root table) to `0000:0600`. It searches the table for a 12-byte name `QCore` with attribute `0xFF`, loads that entry's sectors to `0000:0600` and jumps there.
2. `corefile.asm` prints the kernel ID, reads CMOS, detects a 386 and prints the CPUID vendor string, and enables A20. It copies the GDT from `coregdt.inc` to `OFFSET_GDT` (`0x0500`). It then patches the operand of the far `JMP` at `GDT_INSTALL_END` at runtime to `0x0008:0x0A00`, sets CR0.PE and jumps. Paging is never enabled.
3. `corestg2.asm` (`BITS 32`, `ORG 0x0A00`) loads DS, ES, FS and GS with the flat data selector `0x20`. It loads SS with the stack selector `0x10` and sets ESP to `0x9FC00`, just below the BIOS's extended data area at the top of conventional memory. It then calls `IDT_INITIALISE` and `CPUID_DETECT`, and prints through `vga.inc`. Interrupts stay disabled: the PIC has not been remapped, so IRQ 0–7 would arrive on vectors 8–15 and look like exceptions.

GDT selectors (deliberately not a flat model):
- `0x08`: 32-bit code, base 0, 4GB, execute-only.
- `0x10`: stack. 32-bit (B=1) expand-down, base 0, limit `0x8FFFF` (G=1), so valid offsets are `0x90000`–`0xFFFFFFFF`. In an expand-down segment the limit is the highest *invalid* offset, so a stack overflow below `0x90000` raises `#SS` (which still triple-faults). The base is 0 so that C++ pointers to locals, which are read through DS, work.
- `0x18`: read/write data, DPL 3, base `0x90000`.
- `0x20`: read/write data, base 0, 4GB. Kernel data has to use a base-0 segment because labels are linear addresses (`ORG`).

`ADDR_CLIPBOARD` (`0x90000`) is at the bottom of the stack's range; a deep stack would overwrite it.

Memory used at runtime:
- `0x0500`: GDT (`OFFSET_GDT`).
- `0x0600`–`0x11FF`: QCore. The boot loader loads all 6 sectors as one block, so stage 2 is at `0x0A00`–`0x11FF`. Don't put tables in that range: the GDT used to live at `0x0C00` and overwrote stage 2.
- `0x8000`: IDT (`OFFSET_IDT`), 32 gates in use, room for 256.
- `0x9FC00` and down: stack.

The unused `ADDR_VSCREENS` (`0xE00`), `ADDR_MOUNTS` (`0xF00`) and `ADDR_PROCESSES` (`0x1000`) in `globals.inc`, and `TASKLIST_ADDRESS` (`0x800`) in `taskmng.inc`, point inside QCore. Move them before using them.

Fixed memory addresses live in `Src/include/globals.inc`; see also `Docs/Memory.txt` and `Docs/Boot.txt`.

## Include conventions

- Everything in `Src/include/*.inc` is pulled in with `%include` and assembled inline into each part. There is no linking, so every part carries its own copy of the routines it uses. Boot-sector size (510 bytes) is the tightest limit.
- Headers have `%ifndef _X_INC_` include guards. `display.inc` only emits routines when the caller defines `_USE_PRINT_` and/or `_USE_SHOWHEX_` before including it.
- `display.inc` prints through BIOS `INT 10h` and only works in real mode. In protected mode, use `vga.inc` (`VGA_INIT`, `VGA_PRINT`/`VGA_PRINTLN` with the string in `ESI`, `VGA_PUTCHAR` with the char in `AL`, `VGA_PRINTHEX` with the value in `EAX` and the digit count in `ECX`). It writes straight to `0xB8000` and needs DS and ES to be flat.
- `idt.inc`: one interrupt gate per exception 0–31. Each stub is `ISR_STUB_SIZE` (9) bytes, padded, so gate N points to `ISR_STUBS + N*9`. `ISR_COMMON` reports the exception through `vga.inc` and halts. A fault on the stack itself still triple-faults, because the handler needs a working stack.
- `cpuid.inc`: `CPUID_DETECT` fills `CPUID_FEAT_EDX`/`ECX` (leaf 1) and `CPUID_EXT_FEAT_EDX`/`ECX` (leaf `0x80000001`). Test them with the `CPUID_EDX_*`/`CPUID_EXT_EDX_*` bit defines (e.g. `CPUID_EDX_PAE`, `CPUID_EXT_EDX_NX`). They stay 0 when CPUID or a leaf is missing. `MSR_EFER`/`EFER_NXE` are defined for turning on NX.
- `globals.inc` emits data (`ADDR_*` dwords). Where it is included decides where those bytes land.
- Routines follow a `NAME:` / `NAME_BEGIN:` / `NAME_END:` label pattern and save and restore the registers they use. `PRINT`/`PRINTLN` take a null-terminated string in `SI`. `LOAD_SECTOR` (`drive.inc`) wraps BIOS `INT 13h` AH=02 (CHS addressing). It takes the drive in `DL`, the head in `DH`, the cylinder in `CH`, the sector in `CL`, the count in `AL` and the destination in `DS:DI`, and retries up to 3 times.
