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
        ENT2["<b>Stage 2 entry</b> · corestg2.asm _start<br/>DS/ES/FS/GS = 0x20, SS = 0x10, ESP = 0x9FC00<br/>copy .rodata/.data to 0x2000, clear .bss"]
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
| QKernel → Hello | `IRET` to ring 3 | own page directory, user stack below `0xDFFF0000` |
| Hello → QKernel | `INT 0x80`, `EAX` = `EXIT` | `EBX` = exit code |
| QKernel → TestMod | `call module_main` in ring 0 | return value in `EAX` |
