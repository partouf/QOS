# 64-bit: setting up long mode

Built, step by step (Steps below): the 64-bit image runs QKernel, the modules, the
programs, the ports and `bin/linux`, on the E-350 since 2026-12-19. Still to do: the
network tests under step 6.

**Decided** (2026-12-18, the user): QKernel and every module become 64-bit code. A
kernel that stays 32-bit code and only switches the CPU into long mode (as Mac OS X
10.5/10.6 did) was set aside: in long mode every interrupt gate must lead to 64-bit
code anyway, 32-bit code can't reach memory above 4GB, and 64-bit programs would
have to live below 4GB.

**Decided** (2026-12-19, the user):

- **Two images, 32-bit and 64-bit**, built from the same sources (as `QOS_PAE=0` is
  a build of its own now); a machine gets the one it can run. The 64-bit image on a
  CPU without long mode doesn't boot (QKernel's entry halts with a line). No
  fallback inside one image. `QOS_PAE=0` stays a 32-bit build.
- **The memory layout stays**: QKernel at 1MB, the kernel area at `0xE0000000`, the
  identity-mapped low 4MB. The kernel is small, so the low half is no problem;
  64-bit programs get the space around it (below `0xE0000000` and above 4GB).
  Changed since (2026-12-20, `KernelAddressSpace.md`): QKernel runs in the top
  2GB, the low 4MB is seen there too and is no longer in programs' spaces.
- **QKernel's own entry switches** (left to Claude, the reasons): stage 2 stays
  the same for both images, so they differ only in QKernel and the modules; the
  switch for the boot processor and for the APs (`ap_start.asm`) is then in one
  place, QKernel; stage 2 has little room left in its 11 sectors.
- **The page tables through one recursive PML4 slot** (the user, 2026-12-19): the
  PML4's last entry (since QKernel took that one for the top 2GB: the one before it,
  510) points to the PML4, so every table of the active space is
  visible at fixed addresses, as the PAE kernel's recursive directories are now.
  Physical memory is never mapped as a whole (no direct map).
- **The 64-bit image runs only 64-bit programs** (the user, 2026-12-19): every
  program is rebuilt for it; 32-bit programs (the ports, `bin/linux`'s 32-bit Linux
  programs, Zig's `x86-qos`) run on the 32-bit image. `bin/linux` in the 64-bit
  image runs x86_64 Linux programs. So no compatibility mode for
  programs: exports have the names and argument words a 64-bit build gives them
  (`std::size_t` mangled `m`, 64-bit words), the same for the module and the
  program; nothing translates between 32- and 64-bit callers.
- **Programs cross into the kernel with the normal 64-bit convention** (the user,
  2026-12-19). System calls (`INT 0x80`): the number in `RAX`, the arguments in
  `RDI`, `RSI`, `RDX` (then `RCX`, `R8`, `R9`), the result in `RAX`. Module calls
  (`INT 0x81`): the trampoline stays `mov eax, <Id>; int 0x81; ret` and leaves
  the arguments where a System V call put them; the kernel takes them from the
  saved `RDI`..`R9` and the program's stack above the return address, by the
  export's signature as the convention places them (a span or string_view, two
  words, goes onto the stack whole when only one register is left, and a later
  word may still take that register). In the kernel itself `QOS_CALL` and
  `QOS_C_CALL` are System V already (step 2).

The core of this document is what the processor needs to run 64-bit code: the
checks, the control registers and MSRs, the page tables, the descriptors, and what
64-bit mode then gives (registers, opcodes, memory) and takes away. Then what that
means for QOS's own setup code, the steps, and the choices still open.

## The modes

Long mode (Intel: IA-32e mode) is on when `EFER.LMA` = 1. The CPU sets `LMA` itself
when paging is switched on (`CR0.PG`) with `EFER.LME` = 1 and `CR4.PAE` = 1. Within
long mode, **the code segment decides** what runs:

| `CS` descriptor | Mode | Registers | Addresses |
|---|---|---|---|
| `L` = 1, `D` = 0 | 64-bit mode | `RAX`..`R15`, `RIP`, `XMM0`..`XMM15` | 64-bit (48 used, canonical) |
| `L` = 0, `D` = 1 | compatibility mode | the 32-bit ones, as in protected mode | 32-bit, the low 4GB |

So 64-bit registers and opcodes exist only in a code segment with `L` = 1, and that
segment works only once `LMA` = 1. A 32-bit program could go on running in a
compatibility-mode segment, but the 64-bit image runs only 64-bit programs
(decided above); the kernel and the interrupt handlers must be 64-bit (below).

## Step by step: from protected mode into 64-bit mode

Interrupts off throughout (`CLI`; NMIs can't be stopped, they need a valid IDT
quickly). The code doing the switch must be identity-mapped: it runs at the same
address before and after paging goes on.

1. **Check the CPU**: `CPUID` `0x80000000` must give at least `0x80000001`; leaf
   `0x80000001` `EDX` bit 29 (`LM`, `cpuid::EXT_EDX_LM`, already defined) and leaf 1
   `EDX` bit 6 (`PAE`). Bit 20 (`NX`) as now. Leaf `0x80000008`: `EAX[7:0]` the
   physical address bits (`MAXPHYADDR`), `EAX[15:8]` the linear ones (48).
   Without `LM`: stop with a line on the screen (the 32-bit image is for that machine).
2. **Page tables, four levels** (each a 4KB page of 512 8-byte entries):
   `CR3` -> **PML4** -> **PDPT** -> page directory -> page table.
   - linear address = | sign (16) | PML4 (9) | PDPT (9) | directory (9) | table (9) | offset (12) |
   - every level's entry: `PRESENT` (bit 0), `WRITABLE` (1), `USER` (2), the frame
     from bit 12 up to `MAXPHYADDR`, `NO_EXECUTE` (63, only with `EFER.NXE`). The
     CPU combines the levels: a page is writable or user only if every level above
     it says so too. (In legacy PAE the four PDPT entries may have only `PRESENT`
     and the caching bits; long mode needs `WRITABLE`/`USER` there.)
   - `PS` (bit 7) in a directory entry maps 2MB at once, in a PDPT entry 1GB (if
     `CPUID 0x80000001 EDX` bit 26): handy for the first identity mapping.
   - at first: identity-map the low memory the switch runs in (QOS: the first 4MB,
     QKernel at 1MB), and whatever the kernel touches next.
3. **`CR4.PAE`** = 1 (bit 5). `CR4.PGE` (7) optional, as now.
4. **`CR3`** = the PML4's physical address. Written from 32-bit code it is 32 bits:
   the first PML4 must lie below 4GB (later ones too, while a 32-bit `MOV CR3` exists).
5. **`EFER`** (MSR `0xC0000080`): `LME` (bit 8) = 1, `NXE` (11) as now. `SCE` (0,
   `SYSCALL`) stayed 0 at first, as QOS enters through `INT`; QKernel sets it since for
   Linux programs (step 6).
6. **`CR0.PG`** = 1 (with `PE` and `WP`, as now). The CPU sets `EFER.LMA`: long mode,
   still in compatibility mode because `CS` is the old 32-bit segment.
7. **A GDT with a 64-bit code segment**: `L` (bit 53 of the descriptor) = 1, `D`
   (54) = 0, `P`, `S` = 1, code type, DPL 0. Base and limit are ignored in 64-bit
   mode.
8. **Far jump** to that segment (`JMP 0x08:entry64`, or `PUSH`/`RETF`): now in 64-bit
   mode. From here the code is `BITS 64`.
9. **Data segments**: `DS`, `ES`, `SS` have no base or limit in 64-bit mode; load them
   with a flat data selector, or 0 (a null `SS` is allowed at CPL 0, and the CPU
   loads a null `SS` itself on an interrupt that changes privilege). Then a 64-bit
   `RSP`, 16-byte aligned.
10. **`LGDT` and `LIDT` again** with 10-byte pseudo-descriptors (16-bit limit, 64-bit
    base), once the GDT and IDT are where the 64-bit kernel keeps them.
11. **The IDT, 16 bytes per gate**: offset in three parts (16 + 16 + 32 bits), the
    target selector must be a 64-bit code segment, an `IST` field (bits 32..34: 0 =
    the normal stack, 1..7 = a stack from the TSS). On every interrupt the CPU pushes
    `SS`, `RSP`, `RFLAGS`, `CS`, `RIP` (+ error code), always, also from ring 0, after
    aligning `RSP` to 16. The handler returns with `IRETQ` (`REX.W` + `IRET`).
12. **The TSS in its 64-bit format**: `RSP0`..`RSP2` (no `SS0`), `IST1`..`IST7`, the I/O
    map base (= its size: no bitmap, as now); its GDT descriptor is 16 bytes (type 9,
    the base's upper 32 bits in the second half). `LTR` as now. No hardware task
    switching exists in long mode (QOS uses none).

From real mode (an AP after `SIPI`) the same order works with `PE` and `PG` set in
one `MOV CR0`, or through protected mode first as `ap_start.asm` does now.

## What 64-bit mode gives

- **Registers**: `RAX`, `RBX`, `RCX`, `RDX`, `RSI`, `RDI`, `RBP`, `RSP`, `R8`..`R15`, 64
  bits; their low bytes `SIL`, `DIL`, `SPL`, `BPL`, `R8B`..; `RIP`. `XMM8`..`XMM15`
  (SSE2 is always there in long mode).
- **Opcodes**: the `REX` prefix (`0x40`..`0x4F`): `W` for 64-bit operands, `R`/`X`/`B`
  for the upper registers. The default operand size stays 32 bits; **a 32-bit write
  zeroes the upper half** of the register, an 8/16-bit write doesn't. `MOVSXD`.
  `RIP`-relative addressing (`[rel x]`): position-independent code without a GOT
  base register. `PUSH`/`POP` and near calls move 8 bytes. `MOV` with a 64-bit
  immediate (`MOVABS`). `CMPXCHG16B` (if `CPUID 1 ECX` bit 13). `SWAPGS`,
  `SYSCALL` (both used for Linux programs' calls, step 6), `SYSRET` (not used here).
- **Memory**: 48-bit linear addresses, **canonical** (bits 63..47 all equal: the low
  half `0`..`0x00007FFF'FFFFFFFF`, the high half `0xFFFF8000'00000000`..); a
  non-canonical address raises `#GP` (`#SS` through `RSP`), not `#PF`. Physical up
  to `MAXPHYADDR` (52 at most). Segmentation is gone except `FS`/`GS` bases.
- **`FS`/`GS` bases** as MSRs: `FS_BASE` `0xC0000100`, `GS_BASE` `0xC0000101`,
  `KERNEL_GS_BASE` `0xC0000102` (what `SWAPGS` swaps with). Loading a selector into
  `FS`/`GS` in 64-bit mode sets only the low 32 bits of the base from the descriptor.
  `RDFSBASE`/`WRFSBASE` only with `CR4.FSGSBASE` (bit 16) and the CPU feature; the
  E-350 doesn't have them: `WRMSR`.

## What 64-bit mode takes away

- **Opcodes**: `PUSHA`/`POPA`, `PUSH`/`POP` of `CS`, `DS`, `ES`, `SS`, `LDS`/`LES`,
  `BOUND`, `INTO`, `AAA`/`AAS`/`AAM`/`AAD`/`DAA`/`DAS`, `SALC`, the one-byte `INC`/`DEC`
  (`0x40`..`0x4F` are `REX` now), `ARPL` (`0x63` is `MOVSXD`), far `JMP`/`CALL` with
  an immediate `ptr16:32`, `JCXZ` with 16-bit addresses. All still work in
  compatibility mode.
- **Segmentation**: limits and bases of `CS`, `DS`, `ES`, `SS` are ignored: the
  expand-down stack segment `0x10` checks nothing any more (its overflow check below
  `0x90000` would need a guard page). Call gates are 16 bytes and task gates are gone.
- **v8086 mode** (QOS uses none; `Docs/Graphics.md` lists it as an option for setting
  a video mode: in long mode that option is gone).

### Where QOS used them

Two kinds of asm need a 64-bit form: instructions that 64-bit mode removes
(`PUSHAD`, `PUSH DS`, `PUSHFD`, `IRETD`, `PUSH r32`), found by name, and
instructions that remain but take 64-bit operands there, found only by assembling
QKernel and the modules' asm with `-m64` (all of it assembles now):

- **Control registers** (`MOV` to and from `CR0`, `CR2`, `CR3`, `CR4`) take only 64-bit
  registers.
- **`LGDT`, `LIDT`, `SGDT`** read or write 10 bytes (a 64-bit base), not 6.
- **`RETF`** without `Q` pops a 4-byte `EIP` and `CS`; `[ESP]` addresses through a
  truncated stack pointer. Both assemble in 64-bit mode and go wrong when run.

What was done:

- **Stays 32- or 16-bit code, unchanged**: the boot sector (`boot.asm`,
  `boot_legacy.asm`), stage 1 (`corefile.asm` with `A20.inc`, `mem.inc`, `drive.inc`,
  `coregdt.inc`), stage 2 (`corestg2.asm`, `bios.inc`), the real-mode far jump in
  `ap_start.asm`, QKernel's 32-bit entry in `qkernel.asm`.
- **Width-neutral** (the same code, through a `std::uintptr_t`): the EFLAGS readers
  (`qos/interrupts.h`, `apic.cpp`, `cpu.cpp`, `forwarded_calls.cpp`: `pushf; pop`,
  `PUSHFD` in 32-bit code and `PUSHFQ` in 64-bit code); the control registers
  (`paging::read_cr0`/`read_cr3`, `tasks.cpp`'s `read_cr3`/`write_cr3` and
  `Task::cr3`, `fpu::init`, `CR2` in `idt.cpp`, `perf`'s `CR4`, `probe::control`); the
  descriptor-table pointers (`idt.cpp`'s `Descriptor`, `gdt.cpp`'s `Gdtr`, `probe`'s
  `LIDT`: a packed `std::uint16_t` limit + `std::uintptr_t` base, 6 or 10 bytes);
  `SGDT` in `smp.cpp` into such a copy, then into the AP block's 32-bit fields (it
  would otherwise write 10 bytes into the block).
- **A 64-bit branch** next to the 32-bit code, chosen by what the code is assembled
  as (NASM `%if __?BITS?__ == 64`, C++ `#if defined(__x86_64__)`): `syscall.inc`,
  `irq.inc`, `usermode.inc`, `tasks::detail::switch_stack`, `stacks::call_on_stack`,
  `gdt::load` (`RETFQ`), the fences in `hdaudio` and `radeon` (`[RSP]`), and
  `paging::init` (in 64-bit code paging is on already: it only loads `CR3`). The
  64-bit branches save `RAX`..`R15` instead of `PUSHAD`, leave `DS`/`ES` alone,
  return with `IRETQ`, take System V arguments, keep `RSP` 16-byte aligned at each
  call, and describe their frames in their comments.
- **A constraint letter whose meaning changes**: `"A"` is `EDX:EAX` in 32-bit code
  but `RAX` or `RDX` in 64-bit code, so `atomic64`'s `CMPXCHG8B` assembled and
  returned wrong values (the clock said 1970); found by running it, not by the
  assembler. In 64-bit code `atomic64` is `std::atomic_ref` (one `MOV`, one
  `XCHG`). No other inline asm uses `"A"`.
- **What had to follow them** (C++, not asm), done: `qos::syscall::Frame` (the
  64-bit stub's layout), the first frame of a new task
  (`tasks.cpp`, `R15`..`R12`, `RBX`, `RBP`, `RFLAGS`), `idt.inc`'s exception stubs.

## The FPU and SSE

- `CR0.MP`, `NE`, `CR4.OSFXSR`, `OSXMMEXCPT`: as now (`fpu.cpp`).
- `FXSAVE`/`FXRSTOR` from 64-bit code save `XMM0`..`XMM7` and a 32-bit instruction
  pointer; `FXSAVE64`/`FXRSTOR64` (`REX.W`) all 16 XMM registers and the 64-bit
  pointers. A 64-bit program's state needs the `64` forms.
- AVX, where the processor has it (not the E-350): `CR4.OSXSAVE`, `XCR0` and `XSAVE` (`Avx.md`).
- The 64-bit System V ABI assumes SSE for `float` and `double` and for copying
  structs, and a 128-byte **red zone** below `RSP`: ring 0 code needs
  `-mgeneral-regs-only` (QOS's no-SSE rule) and `-mno-red-zone` (an interrupt in ring
  0 pushes onto the same stack, into the red zone).

## The rest of the machine

Unchanged: the local APIC and I/O APIC (memory-mapped), HPET, the PIT, the PIC, port
I/O, PCI configuration, `CPUID`, `RDTSC`, `RDMSR`/`WRMSR`, `LSL` (`processor_number`
reads the limit of selector `0x40`: still works), MTRRs and PAT. `INT 0x80`/`0x81`
gates keep DPL 3.

## What this means for QOS's setup code

| Now | In long mode |
|---|---|
| Stage 2 jumps to QKernel in protected mode, `EAX` = `BootInfo` | QKernel's entry (`qkernel.asm`) starts `BITS 32`, builds the first tables, steps 1..9, then `kernel_main` in 64-bit mode (decided: not stage 2) |
| `paging::init` turns paging on from C++ (`paging.cpp`, inline asm: `CR4`, `CR3`, `CR0`) | paging is on before any C++ runs: `init` builds the kernel's real tables and only loads `CR3` |
| `ap_start.asm`: real -> protected, `CR4` and `EFER` from the parameter block, `CR3`, `CR0.PG`, `CALL [entry]` | the block's `EFER` gets `LME`; after `CR0.PG` a far jump to a 64-bit segment, `BITS 64`, 64-bit `RSP`, `CALL` |
| PAE: `CR3` -> a 32-byte PDPT of 4 entries; directories seen as one flat array; recursive mapping in the top 8MB | a PML4 per space, the PDPT a page of its own; recursive mapping through one PML4 slot (all four levels reachable); `paging::Entry` keeps its format |
| `QOS_PAE=0` classic paging | impossible in long mode |
| GDT (`gdt.h`): 32-bit code and data, expand-down stack `0x10`, TSS `0x30`, thread base `0x38`, processor `0x40` | `0x08` and `0x18` are 64-bit code segments (only 64-bit programs run); the TSS descriptor two slots at `0x48`; 32-bit kernel code at `0x58`, for the APs' way through protected mode |
| TSS: `SS0:ESP0` per processor and per task on a shared core | `RSP0`; `IST1` for `#DF` and NMI (a known stack): not used yet |
| IDT: 8-byte gates; stubs in `idt.inc`, `irq.inc`, `syscall.inc`, `usermode.inc` (`IRETD`) | 16-byte gates; stubs `BITS 64`, save `RAX`..`R15`, `IRETQ`; the exception line prints `RIP` |
| Entering ring 3: `IRETD` with `0x1B`, `0x2B` | `IRETQ` with a 64-bit user code segment (only 64-bit programs) |
| Thread base: GDT entry `0x38`, loaded into `GS` | `FS_BASE` by `WRMSR` on each switch (and `GS_BASE`, a layer's own: `bin/linux`) |
| `fpu`: `FXSAVE`/`FXRSTOR` | the `64` forms |
| `CR0.WP`, `EFER.NXE`, `CR4.OSFXSR`/`OSXMMEXCPT`, `CR4.PCE` (`perf`) | the same |

The code side (compiling QKernel and modules for x86-64: `-m64 -mno-red-zone
-mgeneral-regs-only`, ELF64 modules with `R_X86_64_*` relocations, the export ABI's
32-bit words, `QOS_C_CALL`, the ABI structs with pointers in them such as
`qos/abi/run.h`) follows from the decision and is listed in the steps below.

## Steps

Each step boots and runs the existing programs and tests.

The 64-bit image is built next to the 32-bit one: `QOS_64=1 ./build.sh kernel
modules` (or single modules) builds its parts into `Output/x86_64` (`$OUT` in
`tools/build_lib.sh`: the same file names as the 32-bit ones in `Output`; the
width's NASM format, `ld` emulation, flags and GCC `libstdc++.a` are chosen there
once) and puts them into `Output/qos64.img` (made from `Output/qos.img` the first
time; then its programs too, step 6), and `QOS_64=1 ./run.sh`
boots that image in `qemu-system-x86_64` (`qemu-system-i386`, `run.sh`'s default,
hides long mode: the 64-bit image then says so and halts).

1. **The switch alone** (done): QKernel's entry (`qkernel.asm` with `-DQOS_64`,
   `Src/include/long_mode.inc`) checks `LM`, builds an identity-mapped PML4 for the
   low 4MB (two 2MB pages; since 2026-12-20 also at `KERNEL_BASE`, the top 2GB,
   where it jumps after the switch: `KernelAddressSpace.md`), enters long mode, checks a 64-bit register through `R8`
   and prints "QKernel: in long mode, 64-bit code and registers" on the screen and
   COM1, then halts (since step 2 it goes on to `kernel_main` instead, without the line). Without `LM` it prints "QKernel: this processor has no long
   mode (64-bit): it takes the 32-bit image" and halts. Both seen in QEMU (KVM,
   `-cpu host`; the second with `qemu-system-i386`).
2. **Descriptors** (done): the first C++ in the 64-bit image. Until
   `kernel_main.cpp` built for it (step 5), a bring-up `kernel_main`
   (`Src/cpp/long_mode/bring_up.cpp`, removed since) ran what was 64-bit already,
   in `kernel_main.cpp`'s order; the entry calls `kernel_main` with the `BootInfo`
   in `RDI`. `QOS_CALL`/`QOS_C_CALL` are the System V convention in 64-bit
   code (`qos/qos.h`). The GDT keeps every selector, with `KERNEL_CODE` a 64-bit
   segment and the 16-byte TSS descriptor at `0x48` (`gdt.h`: `ENTRIES`, the 64-bit
   `Tss` with `RSP0` and `IST1`..`IST7`, not used yet); the IDT has 16-byte gates
   (`idt.cpp`), `idt.inc`'s stubs push the same bytes as quadwords and
   `ISR_COMMON` passes the 64-bit `qos::idt::Frame` (`RIP`, `CS`, `RFLAGS`, `RSP`,
   `SS`) in `RDI`; the exception line prints 16 digits for `RIP` and `CR2`. Seen in
   QEMU: "GDT + TSS 0x48 (64-bit), IDT with 64-bit gates", and a temporary `#UD`
   and `#PF` (`AT 0008:00000000001003C7`, `CR2 0000000040000000`). The 32-bit
   image is byte-identical (QKernel, stage 2, the modules). Found on the way: the
   entry kept the `BootInfo` in `EBX`, which `CPUID` overwrites (now `ESI`; not
   `EBP`, which addresses through `SS`, stage 1's expand-down segment from
   `0x90000`).
3. **The kernel's own memory** (done): `paging`, `frames`, `heap` and
   `device_memory` in the 64-bit image (`qos/kernel/paging.h`: `LONG_MODE`). The
   PAE layout with a PML4 above it: each space has a PML4 (entry 0 its PDPT,
   `RECURSIVE_SLOT` 510 itself; 511 is QKernel's, `KernelAddressSpace.md`) and a whole-page PDPT whose entries 0..3 are the
   low 4GB's directories; the upper levels allow `WRITABLE`/`USER`, the directories
   and tables decide. Through the recursive slot the tables appear from
   `PAGE_TABLES` (`0xFFFFFF00'00000000`), the directories from `PAGE_DIRECTORY`
   (`0xFFFFFF7F'80000000`, the low 4GB's four first: the same flat array as with
   PAE), the PDPTs from `PAGE_DIRECTORY_POINTERS`, the PML4 at `PAGE_MAP`; no
   directory entry is recursive, so all of the low 4GB is usable. `paging::init`
   builds the kernel's tables and only loads `CR3` (paging is on since the entry);
   `create_space`/`destroy_space` make and free the PML4 and PDPT; a table entry is
   stored at once (no halves). `map` and the rest covered only the low 4GB (the
   flat directory array) until programs above 4GB came (step 6). Seen
   in QEMU, 128MB and 6GB: "paging in 4 levels", the memory line, and a temporary
   test: a space made, a user page mapped (also to frame `0x100000`, above 4GB),
   written and read, checked through `frame_at`, `user_writable` and the
   recursive slot, the space freed with every frame back (three times), heap
   blocks allocated and freed. The 32-bit image is byte-identical; the classic
   (`QOS_PAE=0`) build still builds.
4. **Interrupts, time and the other processors** (done). All of QKernel but
   `kernel_main.cpp` now builds for the 64-bit image; the bring-up `kernel_main`
   calls what is 64-bit already, the link drops the rest. For that: the export
   ABI's word is `module_api::Word` (`std::uintptr_t`: 32 bits in the 32-bit image,
   64 in the 64-bit one; results may be a `Word`), `abi/arguments.h`'s `Library`
   holds `std::uintptr_t` addresses, the size checks of `programs::Info` and
   `run::Request` have a value per width, `qkernel.asm` takes every stub in its
   64-bit form. The PIC, the IRQ stubs, the FPU, the clock, the APIC and its timer
   (interrupts on), the keyboard: as in the 32-bit kernel. The APs: the GDT has a
   32-bit kernel code segment `KERNEL_CODE_32` (`0x58`) for their way through
   protected mode, `paging::efer_bits()` has `LME`, so the trampoline
   (`Output/ap_start64.bin`) is in long mode once paging is on, far-jumps into
   `KERNEL_CODE` and calls `ap_main(cpu)` with it in `RDI`; a new task's first
   frame has the 64-bit registers. Seen in QEMU (2 and 6 processors): "APIC:
   enabled, self-test ok", "timer: 100 Hz", "keyboard: IRQ 1 on vector 0x41", "CPUs:
   0x06 of 0x06 started" with every core's line, the timer line after 0.3 s with the
   right UTC; a temporary test: `cpu::run_on_all` on 6 cores, two kernel tasks on a
   shared core taking turns (`BABABA`) and ending. The 32-bit image: all 139 files
   byte-identical.
5. **Modules** (done). The 64-bit image runs `kernel_main.cpp` itself now (the
   bring-up `kernel_main` is gone); until step 6 `run_startup` said "No programs in the
   64-bit image yet" instead of starting them. `qos/kernel/elf.h` has the 64-bit
   format under the same names (`Header`, `ProgramHeader`, `Dynamic`, `Symbol`,
   `Relocation` with its addend; `elf::Address`, `CLASS`, `MACHINE`,
   `DT_RELOCATIONS`, `relocation_type`/`relocation_symbol`), so `module.cpp` loads
   ELF64 PIEs: `DT_RELA` (and refuses `DT_REL`), `R_X86_64_RELATIVE` (word = base +
   addend), `R_X86_64_JUMP_SLOT`/`GLOB_DAT` to the imported export. Modules are
   built with `QOS_MODULE64_FLAGS` (`tools/cxxflags.sh`: `-m64 -mno-red-zone
   -mgeneral-regs-only`), linked with GCC's 64-bit `libstdc++.a`. The export names
   are what g++ writes in 64-bit code: the mangler's `DYNAMIC_EXTENT` is
   `Lm18446744073709551615E` there (`std::size_t` is `m`), and `testmod`'s checks
   compare with g++'s names of both widths (taken from `nm`). Seen in QEMU (2 and 6
   processors, 128MB and 6GB): all 24 modules load and register their exports,
   `ata` and `fs` read the disk (and `fs` the other modules from it), `e1000`'s
   link is up and `netstack` configured, `perf` counts on 6 of 6 cores. The 32-bit
   image is byte-identical (all 139 files).
6. **64-bit programs** (in progress). Done so far:
   - The toolchain: `tools/make_toolchain.sh` with `QOS_ARCH=x86_64` makes
     `x86_64-qos-gcc`/`-g++` (64-bit code, the ABI's stack alignment, `-m
     elf_x86_64`), `cmake/qos-toolchain.cmake` takes `QOS_ARCH` too; `QOS_64=1
     ./build.sh NAME` builds picolibc, `libposix.a`, `libqosrt.a`,
     `libpthread.a`, `libssp_nonshared.a` and the program into `Output/x86_64`
     (its own CMake build there). `Src/user/user.ld` takes its format from `ld -m`
     and has `.rela.dyn`.
   - System calls: the runtime's `system_call` takes and returns
     `std::uintptr_t` (RAX; RDI, RSI, RDX); the kernel reads the frame through
     `syscall::number_or_result`, `argument`, `user_stack` (`qos/abi/syscall.h`,
     the 64-bit `Frame` as `syscall.inc` pushes it); `carry_out` and the
     forwarding slot carry `std::uintptr_t`. The calls behind `carry_out` still
     take 32-bit addresses: enough while programs live below 4GB (the user range
     ends at `0xE0000000`), to widen for programs above 4GB. Widened
     (2026-12-20): the system calls' pointers are `std::uintptr_t`.
   - Module calls: the kernel collects a 64-bit call's words from `RDI`..`R9` and
     the stack as System V placed them, by the export's signature
     (`symbols.cpp`, `collect_words`), and refuses a buffer size above 32 bits
     (`check_arguments` would cut it). The trampoline page's place is in
     `qos/abi/syscall.h` (`TRAMPOLINES`, `trampoline_address`): a 64-bit
     program's `qos::runtime::call` calls the export's trampoline with the
     export's own type.
   - Starting: `write_arguments` lays out `_start(block)`'s frame with 8-byte
     words, 16-byte aligned as after a call; `enter_user` loads `RDI` from it
     (threads too) and no longer loads `FS`. The thread base is the `FS_BASE`
     MSR (`usermode::set_thread_data`); the FPU state `FXSAVE64`/`FXRSTOR64`;
     the runtime's `copy_here` (fork) in its 64-bit form.
   - The linker: `RELA` tables, `R_X86_64_RELATIVE`, `_64`, `GLOB_DAT`,
     `JUMP_SLOT`, `COPY`; constructor lists of 8-byte entries.
   - A thread's first frame (`threads.cpp`) in 8-byte words, returning into a
     stub at the trampoline page's end (`symbols::RETURN_WITH_ZERO`: `xor edi,
     edi; jmp` to `threads::exit`'s trampoline), so a thread whose function
     returns still ends with 0, as `qos/modules/threads.h` promises.
   - Every program and `lib/libsyslog.so` built 64-bit (`QOS_64=1 ./build.sh
     programs`); `bin/linux` was left out at first (below). The startup sequence runs in the 64-bit
     image: `motd`, `ls`, `lspci` exit with 0, the shell takes commands (`ls`,
     `tasklist`: programs starting programs, the shared core), `nettermd` runs;
     `probed`, `sshd`, `lua`, `ftasklist` wait for their ports.
   - The 64-bit test disk: `QOS_64=1 tools/make_test_disk.sh` makes
     `Output/test64.img` from `Output/qos64.img` and `Output/x86_64`'s test
     programs (`make_data_disk.sh` takes `QOS_IMAGE`; no Linux or port programs).
     Run one after another (`sh -c`): `evtest`, `threadtest` (31 checks),
     `tlstest`, `pthreadtest`, `fputest`, `copytest`, `runtest`, `streamtest`,
     `stdiotest`, `jsontest`, `gstest`, `pagestest`, `yieldtest`, `proctest`,
     `envtest`, `tmptest`, `devtest`, `grouptest`, `fstest`, `rlimtest`,
     `forktest`, `spawntest`, `duptest`, `bsptest`: none fails. `frametest 1000 4`
     with 6GB: every page its own, the high frames used up, the memory free again
     (42). Three tests had 32-bit assumptions of their own, now per width:
     `pagestest` made a system call with the 32-bit registers, `runtest` tests
     "another processor" with x86-64's machine number, `fputest`'s main thread
     expected `XMM0`..`7` to survive its own calls (in 64-bit code any call may
     change them: the main thread checks the x87 and `MXCSR` there). Not run:
     what needs a port (`exctest`, `ssltest`, `tracetest`, `cctest`), keys
     (`keytest`, `typing`), the network (`dnstest`, `tcptest`, `socktest`,
     `udpsend`, `udpecho`), `fattest` (on `tools/make_fat16.sh`'s images).

   - The ports: `QOS_64=1 ./ports.sh NAME` builds into the 64-bit sysroot
     (`Output/x86_64/picolibc`), in `Output/ports/build64`, onto
     `Output/qos64.img`; recipes with their own build get `QOS_ARCH`, `QOS_CC`,
     `QOS_CXX` and `QOS_WIDTH_FLAGS` (OpenSSL: the target `qos-x86_64` in
     `ports/openssl.conf`, `SIXTY_FOUR_BIT_LONG`; libbacktrace: ELF64 and 8-byte
     sizes). `cmake/qos-toolchain.cmake` takes `QOS_ARCH`/`QOS_OUTPUT` from the
     environment too, keeps them in the cache and hands them to CMake's
     try-compile projects (else its compiler checks read the 32-bit sysroot's
     include directory as the compiler's own, and the 64-bit one came in as
     `-isystem` ahead of libstdc++'s). All 15 ports build 64-bit;
     `libcrypto.so` is 3.5MB loaded (there was a 4MB limit per library, a fixed table in QKernel's `.bss`: gone, the table is on the kernel heap now). With them the startup
     sequence is whole: `probed` (Lua over TCP: `tools/probe.py`, module calls
     with buffers), `sshd`, `lua`, `ftasklist`; `exctest`, `tracetest`, `cctest`
     (HTTP and HTTPS from a server on the host), `ssltest`, `zexample`,
     `pcre2test` pass. `cctest` without a server ends with a page fault in the
     32-bit image too (a jump into the heap after its failed GETs): not this
     work's.

   - The E-350 runs the 64-bit image (2026-12-19), with `uname` saying
     `x86_64` (the runtime's machine name follows the program's width).
   - `bin/linux` for x86_64 Linux programs (`Docs/LinuxPrograms.md`, "In the
     64-bit image"): they make their calls with `SYSCALL`, so QKernel takes
     that instruction too (`EFER.SCE`, `LSTAR`, a per-core `KERNEL_GS_BASE`
     to reach the TSS's `RSP0`) and passes Linux's calls on to the program's
     `LINUX_ENTRY`, as it does `INT 0x80`s in the 32-bit image; QOS's own calls
     stay `INT 0x80`. `bin/linux` was linked at `0x8000000` (x86_64 Linux
     programs are at `0x400000`), since 2026-12-20 at `0x7F0000000000`
     (`KernelAddressSpace.md`). The tests `linux_syscall`, `linux_glibc`,
     `linux_dup`, `linux_fork`, `linux_exec`, `linux_fb` pass; BusyBox
     (Ubuntu's amd64 `busybox-static`), fbdoom, ffmpeg and mplayer built
     64-bit (`Docs/LinuxGraphics.md`); on the E-350 all four run (fbdoom and
     mplayer from its console).

   Still to do: the network tests (`socktest`, `tcptest`, `dnstest`, UDP: they
   need their peers on the host).

   **Programs above 4GB** (2026-12-20): a second user range,
   `paging::HIGH_USER_START` (4GB) to `HIGH_USER_END` (`0x800000000000`, the
   lower half's end: PML4 entries 0..255). The flat directory array of the
   recursive mapping goes on past the low 4GB (`directory_index` = address /
   2MB), but a directory there exists only once the PML4 and PDPT entries
   over it do: `map()` makes them for a `USER` page (low frames, as every
   table), and every lookup (`has_table`, `user_readable`/`user_writable`,
   `is_mapped`, ...) checks them first; an address past `HIGH_USER_END` is
   refused before it could wrap round in `directory_index`. The walks
   (`count_user_pages`, `copy_user_pages`, `destroy_space`) skip a missing
   PML4 or PDPT entry 512GB or 1GB at a time; `destroy_space` also frees
   those directories and PDPTs. `MAP_PAGES`, `PROTECT_PAGES` and
   `UNMAP_PAGES` accept the range (`is_room_for_pages`); the heap, the stack,
   the libraries and the programs' own segments stay below 4GB (since then a
   program linked above 4GB, as `bin/linux` is, has its segments and heap
   there). Two masks
   that cut addresses to 32 bits were found on the way (`~(PAGE_SIZE - 1)`
   with a 32-bit `PAGE_SIZE`: `program.cpp`, and in `bin/linux`).
   `bin/linux` places a Linux program, its loader, its libraries, its file
   and code `mmap`s and libposix's shared memory there first (sorted lists of
   ranges above 4GB beside the bitmaps below the heap). Tested:
   `data/test/highmemtest` (pages at 4GB, 1TB and below the end, code run
   there, a system call and a module call writing there, refusals past the
   end and non-canonical, a copy has them, copies' frames given back),
   `pagestest`, `forktest`, `frametest` (6GB), `waytest` with its Linux
   client (libwayland, loader and libraries above 4GB).

Tests on each step: `./run.sh --headless` with `SMP=2` and 6 cores, `-m 6144`, under
KVM (descriptors), and the E-350.

## Open choices

- **`IST`**: stacks of their own for `#DF`, NMI and `#MC`, or none (as now: a fault on
  a bad kernel stack then becomes a triple fault).
