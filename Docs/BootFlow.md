# QOS boot flow

How control passes from the BIOS to QKernel, its paging (PAE with NX, or classic), the other processors, the modules and the first programs, on cores of their own or shared ones.
See also `FileSys.txt`; the details of each part are in `Kernel.md` (paging, tasks), `SMP.md`/`StartingCores.md` (the APs) and `Cooperative.md` (shared cores).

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
        MAIN2["<b>stage2_main(boot_drive)</b><br/>VGA + IDT<br/>BiosDisk probe, QosFs<br/>QKernel to 0x100000<br/>mods/pci, mods/ata, mods/fs, etc/trusted_keys from 0x200000<br/>memdisk? E820 memory map into BootInfo"]
        BIOSC[["bios_interrupt<br/>(briefly back to real mode for INT 13h / INT 15h)"]]
    end

    ENT2 -->|"CALL stage2_main"| MAIN2
    MAIN2 <-.->|"INT 13h reads and memdisk check,<br/>INT 15h E820"| BIOSC
    MAIN2 -->|"JMP 0x100000<br/>EAX = pointer to BootInfo"| ENTK

    subgraph PMK ["QKernel on the BSP (own GDT, TSS, IDT, paging)"]
        ENTK["<b>QKernel entry</b> · qkernel.asm _start<br/>ESP = 0x9FC00, clear .bss"]
        KMAIN["<b>kernel_main(BootInfo*)</b><br/>copy BootInfo, continue screen, COM1<br/>GDT + TSSs, IDT, PIC masked, INT 0x80/0x81<br/>paging::init: PAE + NX (or classic; 64-bit: 4 levels)<br/>frames, device memory, memdisk window"]
        DEV["APIC, LAPIC timer 100 Hz, <b>STI</b><br/>keyboard (IRQ 1)<br/>smp: start the APs"]
        MODS["QKernel's own modules' exports<br/>install mods/pci, ata, fs (from memory)<br/>then every other file of mods/ (through fs)<br/>channels' terminals take the screen"]
        START["<b>startup::run</b> · mods/startup<br/>cpus::share(1), if there is an AP<br/>programs::run for each boot program"]
        ENDK(["serve_forever<br/>(the BSP serves system calls and interrupts)"])
    end

    subgraph APS ["QKernel on each AP"]
        TRAMP["<b>ap_start.asm</b> at 0x8000<br/>real mode → PE → CR4.PAE, EFER.NXE (64-bit: LME)<br/>CR3, CR0.PG + WP"]
        SERVE["<b>ap_main</b> → cpu::serve<br/>waits (hlt) for work"]
        OWN["<b>own core</b>: usermode::run<br/>one program in ring 3"]
        SHARED["<b>shared core</b>: tasks::serve_shared<br/>programs as tasks, round robin,<br/>until each yields or rests"]
    end

    ENTK -->|"CALL kernel_main"| KMAIN
    KMAIN --> DEV
    DEV -->|"INIT + STARTUP IPIs,<br/>ApStartBlock at 0x8F00"| TRAMP
    TRAMP --> SERVE
    DEV --> MODS
    MODS -->|"direct call of the export"| START
    START -.->|"cpu::run_on (a free AP)"| OWN
    START -.->|"cpus::share: run_on(serve_shared)<br/>tasks::add (Sharing::ALLOWED)"| SHARED
    SERVE --> OWN
    SERVE --> SHARED
    OWN -->|"EXIT: back to serve"| SERVE
    START -->|"return to kernel_main,<br/>print the clock"| ENDK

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
    Paged: Protected mode + paging<br/>QKernel, own GDT/TSS/IDT<br/>PAE + NX (default) or classic<br/>(64-bit image: long mode)
    Ring3: Ring 3<br/>a program, own address space<br/>IF = 1
    ApReal: AP in real mode<br/>0x8000 trampoline

    RealMode --> PM: CR0.PE + far JMP 0x08 (stage 1)
    PM --> RealMode: bios_interrupt (INT 13h / 15h)
    RealMode --> PM: back from bios_interrupt
    PM --> Paged: JMP 0x100000, then paging init
    Paged --> ApReal: STARTUP IPI (each AP)
    ApReal --> Paged: CR0.PE, CR4/EFER from the BSP, CR3, CR0.PG
    Paged --> Ring3: usermode run (IRET, CS 0x1B), on an AP only
    Ring3 --> Paged: INT 0x80/0x81, interrupt or exception
```

## What is handed over

| From → to | How | Passed along |
|---|---|---|
| BIOS → boot sector | loads sector 1 to `0x7C00` | `DL` = boot drive |
| Boot sector → stage 1 | `JMP 0x0600` | `DL` = boot drive |
| Stage 1 → stage 2 | far `JMP 0x0008:0x0A00` after `CR0.PE` | `DL` = boot drive; GDT at `0x0500`; A20 on |
| Stage 2 → QKernel | `JMP 0x100000` | `EAX` = `qos::BootInfo *` (drive, VGA cursor/colour, E820 map, the boot files `mods/pci`/`ata`/`fs` and `etc/trusted_keys`, the memdisk image's address and sectors) |
| QKernel (BSP) → an AP | INIT + STARTUP IPIs, vector `0x08` | `ApStartBlock` at `0x8F00`: GDTR, CR3 (the kernel's space: classic the directory, PAE the PDPT, 64-bit the PML4), stack top, CPU number, `CR4` bits (`CR4.PAE`), `EFER` bits (`EFER.NXE` when NX is on; 64-bit: `EFER.LME`) |
| QKernel → its modules | `init(Environment)`, then exports called directly in ring 0 | `module_api::Environment`: the boot files, the serial port's lock, the memdisk image mapped at `0xE3000000` (64-bit: `0xFFFFFFFFE3000000`) and its sectors |
| QKernel → `startup` | `startup::run()`, looked up by its mangled name | (none); it calls `cpus::share` and `programs::run` |
| `programs::run` → an AP | `cpu::run_on` (a core of its own) or `tasks::add` (a shared core) | the loaded program (own address space, stack, arguments) |
| AP → a program | `IRET` to ring 3, `EFLAGS.IF` = 1 | own address space, user stack below `0xDFF00000` |
| program → QKernel | `INT 0x80` (system calls: `EXIT`, `YIELD`, ...) or `INT 0x81` (module exports) | `EAX` = call, `EBX`... = arguments (64-bit: `RAX`, then `RDI`, `RSI`, `RDX`; Linux programs' `SYSCALL` arrives in QKernel too, `LongMode.md`); on `EXIT` the AP frees the core, the BSP frees the memory |

## Details

1. `boot.asm` first makes CS:IP `0000:7Cxx` (a far jump: some BIOSes start it as `07C0:0000`) and sets DS and ES to 0 (SeaBIOS leaves them 0, AMI's Aptio on a real machine didn't, and the boot drive was then stored and read through different segments: "Error Copying Sector..."), puts the stack at `0x9000:0000` and reads sector 3 (the root table) to `0000:0600`. It searches the table for a 12-byte name `QCore` with attribute `0xFF`, loads that entry's sectors (stage 1 only) to `0000:0600` and jumps there, with the boot drive in `DL`.
2. `corefile.asm` saves the boot drive, prints the kernel ID, and loads the file `QCore2` (stage 2) to `OFFSET_STAGE2` (`0x0A00`) with `LOAD_FILE` (`Src/include/file.inc`). That re-reads the root table to `OFFSET_ROOTBUF` (`0x7E00`), searches it by name and attribute, and reads the file's sectors; if it fails, stage 1 prints "QCore2 not found or unreadable" and halts. Then it reads CMOS, detects the CPU (a 386 by the flags, then an i686: CPUID with `cmov`, otherwise "Needs an i686 CPU" and halt), prints the CPUID vendor string, and enables A20 (`Src/include/A20.inc`, as Linux does: nothing if it is on already, which most firmware leaves it; else the BIOS, INT 15h AX=2401h; else the keyboard controller, D1h/DFh; else port 92h bit 1, never bit 0; each step checked by comparing `0000:0500` with `FFFF:0510`). It copies the GDT from `coregdt.inc` to `OFFSET_GDT` (`0x0500`). It then loads the boot drive into `DL` (stage 2 receives it there), patches the operand of the far `JMP` at `GDT_INSTALL_END` at runtime to `0x0008:OFFSET_STAGE2`, sets CR0.PE and jumps. Stage 1 and stage 2 don't use paging; QKernel turns it on. Nothing before QKernel checks for PAE or NX (stage 1 only asks for an i686): see 5.
3. Stage 2 starts at `_start` in `corestg2.asm` (the linker script puts its `.entry` section first, at `0x0A00`). It loads DS, ES, FS and GS with the flat data selector `0x20`, SS with the stack selector `0x10`, and sets ESP to `0x98000`, well below the BIOS's extended data area at the top of conventional memory and below memdisk, which puts its code there too and must keep working while stage 2 calls the BIOS (QKernel later puts its own stack at `0x9FC00`: by then nothing needs either). It then acts as a small loader: it copies `.rodata` and `.data` from where the boot sector loaded them (right after `.text`) to their run addresses, and clears `.bss`. Then it calls `stage2_main(boot_drive)` (`Src/cpp/stage2/stage2_main.cpp`, boot drive from `DL`). That initialises VGA and its IDT, probes the boot disk through the BIOS (`BiosDisk`) and loads the file `QKernel` through `QosFs` to `0x100000` and the modules it takes to read the disk, `mods/pci`, `mods/ata` and `mods/fs` (`pci` because `ata` finds AHCI controllers through it; `load_boot_file`; QKernel loads every other module and every program itself, through those) and `etc/trusted_keys` (the keys QKernel checks signatures with, `Docs/Signing.md`), the modules only when their file is of clearance 0 or 1, the keys only of clearance 0, one after another from `FILES_ADDRESS` (`0x200000`), each on a new page, recorded in `BootInfo::files` (name, address, size). It asks whether the boot drive is memdisk's (`find_ram_disk`: INT 13h AH=08h with "MEMDISK?"; GRUB starts it with `linux16`, `Docs/Running.md`) and if so records the image's physical address and size in `BootInfo::ram_disk_address`/`ram_disk_sectors` (0 for a real disk). Just before the jump, stage 2 reads the memory map with BIOS `INT 15h, EAX=E820h` (one 20-byte range per call: 64-bit base, 64-bit length, 32-bit type; up to 32 ranges), letting the BIOS write straight into `BootInfo::memory_map`. It then jumps to QKernel with `EAX` = pointer to the `qos::BootInfo` (`qos/abi/boot_info.h`: magic, size, boot drive, VGA cursor and colour, the memory map, the boot files and the memdisk image; it lives in stage 2's `.bss`). If anything fails, it prints why and returns, and the CPU halts in stage 2's `END`.
4. QKernel starts at `_start` in `qkernel.asm` (at `0x100000`): it sets ESP to `0x9FC00` (stage 2's stack is no longer needed), clears its `.bss` and calls `kernel_main(const BootInfo *)` (`Src/cpp/kernel/kernel_main.cpp`). In the 32-bit image QKernel is linked to run where it's loaded (`Src/Root/qkernel.ld`), so nothing is copied; in the 64-bit image its entry code (`.entry`) runs there, the rest at `KERNEL_BASE` + that (the top 2GB: the entry checks for long mode, maps the low 4MB there too and switches to 64-bit code with paging on, `long_mode.inc`, `Docs/KernelAddressSpace.md`); `qkernel.ld` gives it three page-aligned segments: code (`.text`, R+X), read-only data (`.rodata`, R) and data (`.data` + `.bss`, R+W), and checks that `.bss` ends below the boot files at 2MB. `kernel_main` copies the boot info (stage 2's memory may be reused), continues the screen where stage 2 stopped and the serial output on COM1, then in this order: its own GDT and the TSSs (`qos::gdt`), its IDT, the 8259 PIC remapped (IRQ 0–15 to vectors `0x20`–`0x2F`, instead of the BIOS mapping on 8–15, on top of the CPU exceptions) and fully masked (`qos::pic`, see `Kernel.md`, Hardware interrupts), the IRQ table, the system call gates (`INT 0x80`, `0x81`, DPL 3), the symbol table, **paging** (5), the frame allocator from the memory map (it keeps QKernel, the boot files and the memdisk image in use) and the device memory area; a memdisk image is mapped at `RAM_DISK_START` (`0xE3000000`, NX) for the module `fs`. It prints its status lines: where QKernel is, the boot drive, `CPU: PAE yes/no, NX yes/no; paging PAE with NX` (or `PAE without NX`, `classic`; in the 64-bit image `4 levels (long mode) with NX`), the GDT/TSS, the read-only range and the memory. Then the clock, the APIC (`Docs/APIC.md`): the local APIC enabled and self-tested, the LAPIC timer at 100 Hz, and **`sti`**: from here on the kernel runs with IF = 1 (system calls, module calls and handlers run with IF = 0); the keyboard on IRQ 1 through the I/O APIC; then the APs (6). After that QKernel seeds the random numbers (`Docs/Random.md`), registers the exports of its own modules (`KERNEL_MODULES` in `tools/build_lib.sh`), reads the trusted keys (`signatures::init`) and installs the modules (7), and starts the programs through `startup` (8). When `startup::run` returns, `kernel_main` prints the timer ticks and the clock and goes into `forwarded_calls::serve_forever` for good: the boot processor carries out the programs' system calls, sends the log to COM1 and halts in between (interrupts on), so the BSP keeps serving interrupts (timer, keyboard, its work for the APs) but never runs a program.
5. **Paging** (`qos::paging::init`, `Src/cpp/kernel/memory/paging.cpp`; details in `Kernel.md`): chosen when QKernel is built: PAE by default (`-DQOS_PAE` from `tools/cxxflags.sh`), classic with `QOS_PAE=0` in front of `./compile.sh` or `./build.sh kernel`. With PAE, `init()` first asks CPUID for NX (leaf `0x80000001`, EDX bit 20) and, if it is there, sets `EFER.NXE` (MSR `0xC0000080`) before any entry has bit 63 (without NXE it is a reserved bit and gives `#PF`); `paging::no_execute()` says afterwards whether it did. Paging is still off, so the tables' addresses are physical: it fills the tables of the first 4MB (`KERNEL_LOW_END`) 1:1, with QKernel's `.text`/`.rodata` pages present but not writable and QKernel's data pages (`.rodata` to the end of `.bss`) NX; the rest of low memory stays executable (the AP trampoline runs at `0x8000`). It puts the kernel area's static page tables (`0xE0000000`..`0xE7000000`) into the directories, so every address space can share them by copying the entries, and the recursive entries (classic: entry 1023 to the directory; PAE: entries 508..511 of directory 3 to directories 0..3), with PAE also the 4-entry PDPT. Then, in one `asm` block: `CR4 |= CR4.PAE` (0 for classic), `CR3` = the kernel's space (the PDPT with PAE, the directory otherwise), `CR0 |= PG | WP`. `CR0.WP` makes ring 0 respect read-only pages too. The PAE build doesn't check for PAE before it sets `CR4.PAE`: on a CPU without it that `mov cr4` faults; a CPU with PAE but no NX boots with "paging PAE without NX" (`NO_EXECUTE` is then ignored). In the 64-bit image paging is on since QKernel's entry: `init()` builds the kernel's four-level tables (the kernel area and QKernel in the top 2GB, the recursive entry in PML4 slot 510) and only loads `CR3` (`Docs/LongMode.md`).
6. **The APs** (`qos::smp::start_application_processors`, `Src/cpp/kernel/processors/smp.cpp`; `Docs/SMP.md`, `Docs/StartingCores.md`): the BSP finds the other cores in the ACPI MADT, copies the trampoline (`Src/Root/ap_start.asm`, embedded in QKernel as `ap_start_code`) to `0x8000` and wakes them one at a time with INIT and STARTUP IPIs (vector `0x08`, so the AP starts at `0x0800:0000`), filling in the `ApStartBlock` at `0x8F00` before each: QKernel's GDTR, the kernel's CR3, the stack the BSP prepared for it, its CPU number, and `paging::cr4_bits()`/`efer_bits()`. The AP goes from real mode to protected mode with QKernel's GDT, ORs those bits into `CR4` and (if any) `EFER`, so its paging works with the BSP's PAE tables and NX bits, loads `CR3`, sets `CR0.PG` and `CR0.WP`, switches to its stack and calls `ap_main(cpu)`. That loads the IDT and its own GDT and TSS (each core needs its own `ESP0`), enables its local APIC, checks that the entry is its own (the APIC ID), and enters `cpu::serve`: it halts until the BSP gives it work (`cpu::run_on`). The BSP prints how many arrived; an AP that doesn't is reported with how far it got.
7. **Modules** (`install_modules`; `Docs/Modules.md`): first the boot files stage 2 loaded (`mods/pci`, `mods/ata`, `mods/fs`, from memory), then every other regular file of `mods/` on the disk marked a module (`fs::MODULE`: the QOS format's `ATTR_MODULE`, FAT's attribute `SYSTEM`; a file without it is skipped, and one of a clearance above 1 isn't loaded), read through `fs` (on IDE or AHCI through `ata`, or from the memdisk image). Each one's signature is checked first (`Docs/Signing.md`: refused on a release image, a warning on a development one); then it is loaded into the module area (`0xE0800000`, 64-bit `0xFFFFFFFFE0800000`, code R+X, everything else NX), its `init(Environment)` runs, and its exports are registered; a module that imports from one not installed yet is tried again in the next round, until a round installs nothing more. Then the module `channels`' terminals take over the screen (`screen::attach_terminals`) and QKernel prints the disks `ata` found. Without `fs` QKernel says so and loads nothing from the disk.
8. **Programs** (`run_startup`): QKernel looks up the export `startup::run` of `mods/startup` and calls it directly in ring 0; without it there are no programs. `startup::run` first shares a core (with more than 4 processors a second one too, `Docs/Cooperative.md`): AP 1 (`SHARED_AP`), on any machine that has one, with `cpus::share(1)`, which hands that AP `tasks::serve_shared` for good (`Docs/Cooperative.md`); the programs that allow sharing go there, and `bin/sh` starts its programs only there. Then it starts the boot programs with `programs::run` (`Src/cpp/kernel/programs/run_program.cpp`), as `Src/modules/startup/startup_module.cpp` lists them, with their terminals: `sbin/probed` first, `login --again` on terminals 1, 2, 4 (shown), 5 and 7, the daemons (`DONT_RUN` or `WAIT` when no core is free; `login` and the daemons share AP 1). For each, the BSP claims a core (`cpu::claim_idle`: an idle AP of its own; a shared core only takes programs with `Sharing::ALLOWED`), loads the program into a new address space (`program::load`, its libraries linked; `Kernel.md`, Programs), and hands it over: to a core of its own with `cpu::run_on(core, run_on_this_core, ...)`, to a shared core with `tasks::add` (a task with its own base and kernel stack). On the AP, `usermode::run` enters ring 3 with `IRET` (CS `0x1B`, EFLAGS.IF = 1); on a shared core `serve_shared` switches between its tasks round robin, each running until it yields (`YIELD`), rests (`EVENT_WAIT`, `YIELD` with a time) or ends, and naps the core when all of them rest. On a two-core machine without sharing only one program runs at a time; with one core (`SMP=1`) no program runs. When a program ends, its AP announces it and goes back to `cpu::serve` (or the task goes from the shared core); the BSP frees its memory.

### GDT selectors

GDT selectors (deliberately not a flat model):
- `0x08`: 32-bit code, base 0, 4GB, execute-only.
- `0x10`: stack. 32-bit (B=1) expand-down, base 0, limit `0x8FFFF` (G=1), so valid offsets are `0x90000`–`0xFFFFFFFF`. In an expand-down segment the limit is the highest *invalid* offset, so a stack overflow below `0x90000` raises `#SS` (which still triple-faults). The base is 0 so that C++ pointers to locals, which are read through DS, work.
- `0x18`: read/write data, DPL 3, base `0x90000`.
- `0x20`: read/write data, base 0, 4GB. Kernel data has to use a base-0 segment because the linker places everything at linear addresses.
- `0x28` / `0x30`: 16-bit code / data, base 0, limit 64KB. Only `bios_interrupt` uses them, on its way back to real mode.

That is stage 1's GDT (at `0x500`), used by stages 1 and 2. QKernel loads its own (`Src/cpp/kernel/processors/gdt.cpp`, `qos/kernel/gdt.h`, in its `.data`): `0x08` kernel code, `0x10` kernel stack and `0x20` kernel data as above, plus `0x18` user code and `0x28` user data (DPL 3, base 0, 4GB; flat, because paging's user bit does the protection; use them with RPL 3, i.e. `0x1B`/`0x2B`) `0x30` the processor's TSS, `0x38` user data from the running thread's base (`SET_THREAD_BASE`, for GS) and `0x40` no segment: its limit is the processor's number (each processor has a GDT and a TSS of its own, in its `cpu::Cpu`). In the 64-bit image `0x08` and `0x18` are 64-bit code segments, the TSS (its descriptor 16 bytes) is at `0x48`, and `0x58` is 32-bit kernel code for the APs' start. A TSS is only used for `SS0:ESP0` (64-bit: `RSP0`), the kernel stack the CPU switches to when ring 3 is interrupted (`qos::gdt::set_kernel_stack`; on a shared core it changes with each task); there is no I/O permission bitmap. GDT and TSSs must be in writable memory: the CPU sets accessed and busy bits in them.

### Stage 2 sections

Stage 2 sections (`Src/Root/corestg2.ld`):
- `.text` (with `.entry` first) runs at `0x0A00`, where it is loaded.
- `.rodata` runs at `0x2000` and `.data` right after it. Both are stored right after `.text` in the image. Their load addresses are explicit (`AT(...)`): without that, `ld` aligns the load address of `.data` itself, which left a gap the loader didn't expect.
- `.bss` runs at `0x3000` and takes no bytes in the image. `.rodata` + `.data` must stay below 4KB to end before it; `ld` fails with "section .bss VMA ... overlaps section .rodata" otherwise.
- The script defines `__rodata_start`/`_load`/`_size`, `__data_start`/`_load`/`_size` and `__bss_start`/`__bss_end` for the loader in `corestg2.asm`, and discards `.note.*`, `.comment` and `.eh_frame`. Any section it doesn't place (e.g. `.init_array` from a global constructor) ends up as an orphan section; check `Output/corestg2.map`.

### Memory used at runtime

Memory used at runtime:
- `0x0500`: GDT (`OFFSET_GDT`).
- `0x0600`–`0x09FF`: stage 1 (`QCore`); `0x0A00`–`0x1FFF`: stage 2 (`QCore2`) as loaded (at most 11 sectors). Don't put tables in that range: the GDT used to live at `0x0C00` and overwrote stage 2.
- `0x2000`: stage 2 `.rodata`, then `.data`.
- `0x3000`: stage 2 `.bss`, including the IDT (a C++ array of 256 gates), BiosDisk's 9KB read buffer and the `BootInfo`. `OFFSET_IDT` (`0x8000`) in `globals.inc` is no longer used.
- `0x7E00`: root directory buffer used by `LOAD_FILE` in stage 1 (`OFFSET_ROOTBUF`).
- `0x8000`-`0x8FFF`: once QKernel runs, the AP startup trampoline (`Src/Root/ap_start.asm`, copied there by `qos::smp`) and its parameter block `ApStartBlock` at `0x8F00` (`Docs/SMP.md`). It stays executable (no NX on low memory outside QKernel).
- `0x98000` and down: stage 2's stack; `0x9FC00` and down: QKernel's (the boot processor's). The APs' stacks are in the kernel area.
- `0x100000`: QKernel, linked there (64-bit: at `0xFFFFFFFF80000000` + that), in page-aligned segments: `.text` from `0x100000`, then `.rodata`, `.data` and `.bss` (where: `Output/qkernel.map`, `Output/x86_64/qkernel.map`). `.bss` holds the kernel's page directories (PAE: four and the PDPT), the page tables of the first 4MB and of the kernel area (static: 28 tables, PAE 56), the 128KB frame usage table, the 128KB file buffer (`files`) and the like. It must end below 2MB (`qkernel.ld` checks); the file itself at most 1MB.
- `0x200000`..`0x400000`: the boot files stage 2 loaded (`mods/pci`, `mods/ata`, `mods/fs`, `etc/trusted_keys`) (`FILES_ADDRESS`, each on a new page), kept in use by the frame allocator. Physical memory not in use is handed out by `qos::frames`.
- The memdisk image (when booted through memdisk): where memdisk put it (`BootInfo::ram_disk_address`); kept in use by the frame allocator, mapped at `0xE3000000`.
- Linear, the same in every address space: the first 4MB 1:1; `0xE0000000`..`0xE7000000`, the kernel area: kernel stacks (`0xE0000000`), ring 0 modules (`0xE0800000`), the I/O APIC and local APIC register pages and the scratch page (`0xE0FFD000`..`0xE1000000`), the kernel heap (`0xE1000000`), the memdisk image (`0xE3000000`), devices' memory for modules (`0xE5000000`); the recursive mapping at the top (classic `0xFFC00000`, PAE `0xFF800000`). Programs use `0x400000`..`0xE0000000` of their own space. Everything else is not present. In the 64-bit image (`qos/kernel/paging.h`) the kernel is all in the top 2GB: the first 4MB at `0xFFFFFFFF80000000`, the kernel heap from `0xFFFFFFFF80400000` to `0xFFFFFFFFC0000000`, the rest of the kernel area at the addresses above + `0xFFFFFFFF00000000`; programs have `0x10000`..`0xE0000000` and 4GB..`0x800000000000`.

`ADDR_CLIPBOARD` (`0x90000`) is at the bottom of the stack's range; a deep stack would overwrite it. The unused `ADDR_VSCREENS` (`0xE00`), `ADDR_MOUNTS` (`0xF00`) and `ADDR_PROCESSES` (`0x1000`) in `globals.inc` point inside QCore2 (stage 2). Move them before using them.

Fixed memory addresses live in `Src/include/globals.inc`.
