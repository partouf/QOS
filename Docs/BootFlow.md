# QOS boot flow

How control passes from the BIOS to QKernel and its first program and module.
See also `Boot.txt`, `Memory.txt` and `FileSys.txt`.

## Stages

```mermaid
flowchart TD
    BIOS([BIOS]) -->|"loads sector 1 to 0x7C00<br/>DL = boot drive"| BOOT

    subgraph RM1 ["Real mode, 16-bit"]
        BOOT["<b>Boot sector</b> · Src/boot.asm<br/>stack 0x9000:0000<br/>read root table (sector 3) to 0x0600<br/>find 'QCore' with attribute 0xFF"]
        STG1["<b>Stage 1: QCore</b> · Src/Root/corefile.asm<br/>at 0x0600<br/>LOAD_FILE 'QCore2' to 0x0A00<br/>read CMOS, check 386, CPUID + cmov<br/>enable A20, copy GDT to 0x0500"]
    end

    BOOT -->|"load QCore's sectors to 0x0600<br/>JMP 0x0600, DL = drive"| STG1
    STG1 -->|"set CR0.PE<br/>far JMP 0x0008:0x0A00"| ENT2

    subgraph PM2 ["Protected mode, 32-bit, no paging (stage 1 GDT)"]
        ENT2["<b>Stage 2 entry</b> · corestg2.asm _start<br/>DS/ES/FS/GS = 0x20, SS = 0x10, ESP = 0x98000<br/>copy .rodata/.data to 0x2000, clear .bss"]
        MAIN2["<b>stage2_main(boot_drive)</b><br/>VGA + IDT<br/>BiosDisk probe, QosFs<br/>QKernel to 0x100000<br/>Hello, TestMod from 0x200000<br/>E820 memory map into BootInfo"]
        BIOSC[["bios_interrupt<br/>(briefly back to real mode for INT 13h / INT 15h)"]]
    end

    ENT2 -->|"CALL stage2_main"| MAIN2
    MAIN2 <-.->|"INT 13h reads,<br/>INT 15h E820"| BIOSC
    MAIN2 -->|"JMP 0x100000<br/>EAX = pointer to BootInfo"| ENTK

    subgraph PMK ["Protected mode, QKernel (own GDT, TSS, IDT, paging)"]
        ENTK["<b>QKernel entry</b> · qkernel.asm _start<br/>ESP = 0x9FC00, clear .bss"]
        KMAIN["<b>kernel_main(BootInfo*)</b><br/>copy BootInfo, continue screen<br/>GDT + TSS, IDT, INT 0x80 gate<br/>paging::init (CR0.PG, CR0.WP)<br/>frames from the memory map"]
        HELLO["<b>Hello</b> · ring 3<br/>program::load: own address space<br/>usermode::run: IRET to 0x400000"]
        MOD["<b>TestMod</b> · ring 0<br/>module::load at 0xE0800000<br/>module::run: call module_main"]
        ENDK(["END: halt loop"])
    end

    ENTK -->|"CALL kernel_main"| KMAIN
    KMAIN -->|"run Hello"| HELLO
    HELLO -->|"INT 0x80 EXIT<br/>run() returns the code"| KMAIN
    KMAIN -->|"run TestMod"| MOD
    MOD -->|"return value"| KMAIN
    KMAIN -->|"return"| ENDK

    %% failures
    BOOT -.->|"QCore not found"| FAIL0(["halt"])
    STG1 -.->|"QCore2 missing, or no CPUID/cmov:<br/>'Needs an i686 CPU'"| FAIL1(["halt"])
    MAIN2 -.->|"disk or file error: print, return"| FAIL2(["stage 2 END: halt"])
    KMAIN -.->|"CPU exception: red EXCEPTION line"| FAIL3(["halt"])
```

## CPU mode and paging

```mermaid
stateDiagram-v2
    direction LR
    [*] --> RealMode: BIOS
    RealMode: Real mode<br/>boot sector, stage 1
    PM: Protected mode<br/>stage 2, no paging<br/>GDT at 0x0500
    Paged: Protected mode + paging<br/>QKernel, own GDT/TSS/IDT
    Ring3: Ring 3<br/>Hello, own address space

    RealMode --> PM: CR0.PE + far JMP 0x08 (stage 1)
    PM --> RealMode: bios_interrupt (INT 13h / 15h)
    RealMode --> PM: back from bios_interrupt
    PM --> Paged: JMP 0x100000, then paging init
    Paged --> Ring3: usermode run (IRET, CS 0x1B)
    Ring3 --> Paged: INT 0x80 (EXIT) or exception
```

## What is handed over

| From → to | How | Passed along |
|---|---|---|
| BIOS → boot sector | loads sector 1 to `0x7C00` | `DL` = boot drive |
| Boot sector → stage 1 | `JMP 0x0600` | `DL` = boot drive |
| Stage 1 → stage 2 | far `JMP 0x0008:0x0A00` after `CR0.PE` | `DL` = boot drive; GDT at `0x0500`; A20 on |
| Stage 2 → QKernel | `JMP 0x100000` | `EAX` = `qos::BootInfo *` (drive, VGA cursor/colour, E820 map, boot files) |
| QKernel → Hello | `IRET` to ring 3 | own page directory, user stack below `0xDFF00000` |
| Hello → QKernel | `INT 0x80`, `EAX` = `EXIT` | `EBX` = exit code |
| QKernel → TestMod | `call module_main` in ring 0 | return value in `EAX` |


## Details

1. `boot.asm` first makes CS:IP `0000:7Cxx` (a far jump: some BIOSes start it as `07C0:0000`) and sets DS and ES to 0 (SeaBIOS leaves them 0, AMI's Aptio on a real machine didn't, and the boot drive was then stored and read through different segments: "Error Copying Sector..."), puts the stack at `0x9000:0000` and reads sector 3 (the root table) to `0000:0600`. It searches the table for a 12-byte name `QCore` with attribute `0xFF`, loads that entry's sectors (stage 1 only) to `0000:0600` and jumps there, with the boot drive in `DL`.
2. `corefile.asm` saves the boot drive, prints the kernel ID, and loads the file `QCore2` (stage 2) to `OFFSET_STAGE2` (`0x0A00`) with `LOAD_FILE` (`Src/include/file.inc`). That re-reads the root table to `OFFSET_ROOTBUF` (`0x7E00`), searches it by name and attribute, and reads the file's sectors; if it fails, stage 1 prints "QCore2 not found or unreadable" and halts. Then it reads CMOS, detects the CPU (a 386 by the flags, then an i686: CPUID with `cmov`, otherwise "Needs an i686 CPU" and halt), prints the CPUID vendor string, and enables A20 (`Src/include/A20.inc`, as Linux does: nothing if it is on already, which most firmware leaves it; else the BIOS, INT 15h AX=2401h; else the keyboard controller, D1h/DFh; else port 92h bit 1, never bit 0; each step checked by comparing `0000:0500` with `FFFF:0510`). It copies the GDT from `coregdt.inc` to `OFFSET_GDT` (`0x0500`). It then loads the boot drive into `DL` (stage 2 receives it there), patches the operand of the far `JMP` at `GDT_INSTALL_END` at runtime to `0x0008:OFFSET_STAGE2`, sets CR0.PE and jumps. Stage 1 and stage 2 don't use paging; QKernel turns it on.
3. Stage 2 starts at `_start` in `corestg2.asm` (the linker script puts its `.entry` section first, at `0x0A00`). It loads DS, ES, FS and GS with the flat data selector `0x20`, SS with the stack selector `0x10`, and sets ESP to `0x98000`, well below the BIOS's extended data area at the top of conventional memory and below memdisk, which puts its code there too and must keep working while stage 2 calls the BIOS (QKernel later puts its own stack at `0x9FC00`: by then nothing needs either). It then acts as a small loader: it copies `.rodata` and `.data` from where the boot sector loaded them (right after `.text`) to their run addresses, and clears `.bss`. Then it calls `stage2_main(boot_drive)` (`Src/cpp/stage2/stage2_main.cpp`, boot drive from `DL`). That initialises VGA and its IDT, probes the boot disk through the BIOS (`BiosDisk`) and loads the file `QKernel` through `QosFs` to `0x100000` and the modules it takes to read the disk, `mods/pci`, `mods/ata` and `mods/fs` (`pci` because `ata` finds AHCI controllers through it; `load_boot_file`; QKernel loads every other module and every program itself, through those two), one after another from `FILES_ADDRESS` (`0x200000`), each on a new page, recorded in `BootInfo::files` (name, address, size), then jumps to QKernel with `EAX` = pointer to a `qos::BootInfo` (`qos/abi/boot_info.h`: magic, size, boot drive, VGA cursor and colour, and the physical memory map; it lives in stage 2's `.bss`). Just before the jump, stage 2 reads the memory map with BIOS `INT 15h, EAX=E820h` (one 20-byte range per call: 64-bit base, 64-bit length, 32-bit type; up to 32 ranges), letting the BIOS write straight into `BootInfo::memory_map`. Before jumping it reads the memory map. If anything fails, it prints why and returns, and the CPU halts in stage 2's `END`.
4. QKernel starts at `_start` in `qkernel.asm` (at `0x100000`): it sets ESP to `0x9FC00` (stage 2's stack is no longer needed), clears its `.bss` and calls `kernel_main(const BootInfo *)` (`Src/cpp/kernel/kernel_main.cpp`). That copies the boot info, continues the screen where stage 2 stopped, installs its own GDT and TSS and its own IDT, turns paging on (`qos::paging::init()`), sets up the frame allocator, prints its status, loads `testmod` into the module area, checks it and registers its exports (`qos::module`, `qos::symbols`), then loads `ls` into its own address space and runs it in ring 3 (`qos::program`). Boot files are looked up by name in `BootInfo::files`. QKernel is linked to run where it's loaded (`Src/Root/qkernel.ld`), so nothing is copied. `qkernel.ld` gives it three page-aligned segments: code (`.text`, R+X), read-only data (`.rodata`, R) and data (`.data` + `.bss`, R+W). The padding up to each page boundary is part of the file, which is why QKernel is about 8KB. Interrupts are off until the LAPIC timer starts (`Docs/APIC.md` milestone 4); from then on the kernel runs with IF = 1, programs with IF = 0. The 8259 PIC is remapped early in `kernel_main` (IRQ 0–15 to vectors `0x20`–`0x2F`, instead of the BIOS mapping on 8–15, on top of the CPU exceptions) and fully masked (`qos::pic`, see `Kernel.md`, Hardware interrupts).

### GDT selectors

GDT selectors (deliberately not a flat model):
- `0x08`: 32-bit code, base 0, 4GB, execute-only.
- `0x10`: stack. 32-bit (B=1) expand-down, base 0, limit `0x8FFFF` (G=1), so valid offsets are `0x90000`–`0xFFFFFFFF`. In an expand-down segment the limit is the highest *invalid* offset, so a stack overflow below `0x90000` raises `#SS` (which still triple-faults). The base is 0 so that C++ pointers to locals, which are read through DS, work.
- `0x18`: read/write data, DPL 3, base `0x90000`.
- `0x20`: read/write data, base 0, 4GB. Kernel data has to use a base-0 segment because the linker places everything at linear addresses.
- `0x28` / `0x30`: 16-bit code / data, base 0, limit 64KB. Only `bios_interrupt` uses them, on its way back to real mode.

That is stage 1's GDT (at `0x500`), used by stages 1 and 2. QKernel loads its own (`Src/cpp/kernel/gdt.cpp`, `qos/kernel/gdt.h`, in its `.data`): `0x08` kernel code, `0x10` kernel stack and `0x20` kernel data as above, plus `0x18` user code and `0x28` user data (DPL 3, base 0, 4GB; flat, because paging's user bit does the protection; use them with RPL 3, i.e. `0x1B`/`0x2B`) and `0x30` its TSS. The TSS is only used for `SS0:ESP0`, the kernel stack the CPU switches to when ring 3 is interrupted (`qos::gdt::set_kernel_stack`); there is no I/O permission bitmap. GDT and TSS must be in writable memory: the CPU sets accessed and busy bits in them.

### Stage 2 sections

Stage 2 sections (`Src/Root/corestg2.ld`):
- `.text` (with `.entry` first) runs at `0x0A00`, where it is loaded.
- `.rodata` runs at `0x2000` and `.data` right after it. Both are stored right after `.text` in the image. Their load addresses are explicit (`AT(...)`): without that, `ld` aligns the load address of `.data` itself, which left a gap the loader didn't expect.
- `.bss` runs at `0x3000` and takes no bytes in the image. `.rodata` + `.data` must stay below 4KB to end before it; `ld` fails with "section .bss VMA ... overlaps section .rodata" otherwise.
- The script defines `__rodata_start`/`_load`/`_size`, `__data_start`/`_load`/`_size` and `__bss_start`/`__bss_end` for the loader in `corestg2.asm`, and discards `.note.*`, `.comment` and `.eh_frame`. Any section it doesn't place (e.g. `.init_array` from a global constructor) ends up as an orphan section; check `Output/corestg2.map`.

### Memory used at runtime

Memory used at runtime:
- `0x0500`: GDT (`OFFSET_GDT`).
- `0x0600`–`0x09FF`: stage 1 (`QCore`); `0x0A00`–`0x11FF`: stage 2 (`QCore2`) as loaded. Don't put tables in that range: the GDT used to live at `0x0C00` and overwrote stage 2.
- `0x2000`: stage 2 `.rodata`, then `.data`.
- `0x3000`: stage 2 `.bss`, including the IDT (a C++ array of 32 gates) and BiosDisk's 9KB read buffer. `OFFSET_IDT` (`0x8000`) in `globals.inc` is no longer used.
- `0x7E00`: root directory buffer used by `LOAD_FILE` in stage 1 (`OFFSET_ROOTBUF`).
- `0x8000`-`0x8FFF`: once QKernel runs, the AP startup trampoline (`Src/Root/ap_start.asm`, copied there by `qos::smp`) and its parameter block at `0x8F00` (`Docs/SMP.md`).
- `0xE0000000`..`0xE1000000`: the kernel area, the same in every address space: kernel stacks (`0xE0000000`), ring 0 modules (`0xE0800000`), then the I/O APIC and local APIC register pages and the scratch page (the last three pages).
- `0x100000`: QKernel: `.text` from `0x100000`, `.rodata` from `0x101000`, `.data` from `0x102000`, then `.bss` with the page directory, the first page table and the 128KB frame usage table (up to about `0x126000`). Physical memory above that is handed out by `qos::frames`. With paging on, only the first 4MB is mapped.
- `0x200000`..`0x400000`: the boot files stage 2 loaded (`mods/pci`, `mods/ata`, `mods/fs`) (`FILES_ADDRESS`, each on a new page), kept in use by the frame allocator.
- `0x98000` and down: stage 2's stack; `0x9FC00` and down: QKernel's (the boot processor's).

`ADDR_CLIPBOARD` (`0x90000`) is at the bottom of the stack's range; a deep stack would overwrite it. The unused `ADDR_VSCREENS` (`0xE00`), `ADDR_MOUNTS` (`0xF00`) and `ADDR_PROCESSES` (`0x1000`) in `globals.inc` point inside QCore. Move them before using them.

Fixed memory addresses live in `Src/include/globals.inc`; see also `Docs/Memory.txt` and `Docs/Boot.txt`.
