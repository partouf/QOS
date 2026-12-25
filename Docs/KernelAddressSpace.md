# The kernel's place in a program's address space

The options and what each costs (2026-12-20). Chosen and built: K1,
QKernel in the upper half in the 64-bit image (below, "K1 as built"), and L1,
`bin/linux` far away ("`bin/linux` far away as built"); K2, L2 and L3 are the
options not taken. Why it came up: Linux programs whose addresses collide with
QKernel and `bin/linux` (Claude Code's musl build). Related: `Kernel.md`
(paging, address spaces, system calls), `LongMode.md` (the 64-bit setup),
`LinuxPrograms.md` ("Memory", "Dynamic programs"), `StartingCores.md` (the
APs' start), `Modules.md` (module calls).

## What started it

musl on QOS (2026-12-20, QEMU, 64-bit image): static musl programs run under
`bin/linux` (`Src/user/linux/tests/glibc.c`, `threads.c` and `exec.c` built
with `zig cc -target x86_64-linux-musl -static`: all checks pass), and so do
dynamic ones: musl 1.2.5's `libc.so` built with gcc 16.2, on the data
partition as `/data/linux/lib/ld-musl-x86_64.so.1` (the loader is musl's
`libc.so` itself), a program with a `.so` of its own (constructor, a call
into it, `dlopen`, `dlsym`) passes. The pieces are in `Output/ports/musl/`.

Claude Code's musl build (`@anthropic-ai/claude-code-linux-x64-musl`
2.1.353, 315MB, a Bun program) then stops before its first system call:
`linux: /data/claude/claude: no room for it at its addresses`. It is
`ET_EXEC`, linked by lld: segments at fixed addresses from `0x200000` to
`0x176C7000` (375MB). lld starts x86_64 programs at `0x200000`, so other
lld-linked Linux programs meet the same.

## Why addresses collide

Every program has an address space of its own (its page tables, in CR3
while it runs): `0x400000` in two programs are two entries in two sets of
tables. Overlap between programs is normal. A collision is within one
address space, where an address maps one frame. In a Linux program's space
there were three tenants (before K1 and L1):

| Tenant | Where | Why there |
|---|---|---|
| QKernel's part | the first 4MB (`KERNEL_LOW_END`: QKernel at 1MB, low memory, video), the kernel area `0xE0000000`..`0xE7000000`, the recursive slot | mapped in every space (below) |
| `bin/linux` | its image at `0x8000000` (64-bit), its heap from `0x10000000` (+ up to 256MB, ASLR) to `0xC0000000`, thread stacks, `lib/` at `0xD0000000` | the Linux program runs inside `bin/linux`'s space: a Linux system call is a function call into it |
| the Linux program | its segments; a fixed-address one where it says, today within `0x400000`..`0x8000000` (124MB) | |

Claude's binary collides with the first two: `0x200000`..`0x400000` is
QKernel's, `0x8000000` is `bin/linux`'s image, `0x10000000` on its heap.

### Why the kernel is in every space

On `SYSCALL`, `INT 0x80` or an interrupt the CPU takes the handler's
address (`LSTAR`, the IDT), the kernel stack (the TSS's `RSP0`), changes to
ring 0 and jumps; it doesn't touch CR3 (only `MOV CR3` does). So the
handler's first instruction is fetched, and the CPU's frame pushed, through
the program's tables: the IDT, GDT, TSS, the entry code and the kernel stack
must be mapped there (without `USER`: ring 3 can't touch them, but the
addresses are taken). Missing, the fetch faults, the fault's handler is
missing too: a double fault, then a triple fault (reset).

QKernel also relies on it: with the program's tables active, system calls
and module exports use the program's buffers in place, at the program's own
addresses, after checking them (`paging::user_readable`/`user_writable`,
the module call handler's check of every buffer and text in an export's
signature). `fs` reads a file straight into the program's buffer.

## The kernel: the options

### K1. QKernel in the upper half (64-bit)

QKernel linked at `0xFFFFFFFF80100000` (the top 2GB, `-mcmodel=kernel`:
its code keeps 32-bit sign-extended addresses), the low 4MB mapped there as
well (physical `p` at `0xFFFFFFFF80000000 + p`), and no longer copied into
programs' spaces; `USER_START` lower in 64-bit. The CR3 stays the program's,
buffers are used in place as now. What it touches (found 2026-12-20):

- `Src/Root/qkernel.ld`: the `.entry` section at its load address (stage 2
  jumps to `0x100000` in 32-bit code, paging off), the rest at the high
  address with `AT(...)` for the flat binary; `__text_start` and the
  `ASSERT` on `__bss_end` in physical terms. A `KERNEL_BASE` (`--defsym`, 0
  for the 32-bit image) keeps one script.
- `Src/Root/qkernel.asm`, `Src/include/long_mode.inc`: 32-bit code using
  high symbols minus `KERNEL_BASE` (clearing `.bss`, the boot tables,
  `early_cursor`, the GDT pointer); the boot tables map the low 4MB twice
  (PML4 entry 0 and 511, PDPT entry 510, the same directory); after the far
  jump, a jump to the high half; `RSP` the stack's high alias; the
  BootInfo's high alias to `kernel_main`.
- The recursive slot: PML4 entry 511 today (`RECURSIVE_SLOT`), which is
  where the top 2GB is. It moves to 510; `PAGE_TABLES`, `PAGE_DIRECTORY`,
  `PAGE_DIRECTORY_POINTERS`, `PAGE_MAP` follow from it (`qos/kernel/paging.h`).
- `paging.cpp`: a kernel table's frame is its address minus the offset
  (`frame_of`, `kernel_space()`, `init`'s read-only and no-execute pages);
  a static PDPT and directory for the high half over the same
  `low_tables`; `finish_space` copies PML4 entry 511 into every space;
  `is_kernel_entry` without the low 4MB in 64-bit.
- `-mcmodel=kernel` in `QOS_KERNEL64_FLAGS` (`tools/cxxflags.sh`). NASM
  stubs that load a symbol into a 32-bit register (`MOV ESI, symbol`) fail
  to link there and need changing.
- AP start (`smp.cpp`, `ap_start.asm`): `ApStartBlock::entry` stays 32
  bits (a top-2GB address sign-extends: `MOVSXD`); the GDT base the
  trampoline loads in protected mode is the physical one; the boot
  processor's stack (`BSP_STACK_TOP`) its high alias. The trampoline at
  `0x8000` runs in the kernel's space, which keeps the low 4MB 1:1.
- Low memory by physical address, wherever a program's space may be active:
  `Src/cpp/common/vga.cpp` (`0xB8000`, the BIOS data area's cursor), the
  module `channels` (`screen.cpp`, `canvas.cpp`: `0xB8000`; `font.cpp`:
  `0xA0000`). A low-memory base in `qos/memory.h` (`0` in 32-bit code,
  stage 2 included) for all of them. Boot-time reads in the kernel's own
  space (ACPI's search of the EBDA and `0xE0000`, the trampoline copy) can
  stay.
- Already 64-bit: the IDT's offsets, the TSS descriptor's base, `LSTAR`,
  `KERNEL_GS_BASE`, modules' imports (`JUMP_SLOT`/`GLOB_DAT`, any address).
- Not checked: code that keeps a kernel pointer in 32 bits (it compiles,
  and truncates). The kernel area (`0xE0000000`) stays below 4GB (it moved to
  the top 2GB as well: "K1 as built").

Gives: programs the low 4MB (Linux programs from `0x200000`). Costs: the
change above, nothing per call. The 32-bit image unchanged.

#### K1 step by step

Each step boots and is tested before the next (64-bit image, `QOS_64=1`:
`./run.sh` with 6 processors and with `SMP=2`; the programs started by
`mods/startup` exit as usual, `sh` answers, `serial.log` has no
`EXCEPTION`). The 32-bit image builds and boots unchanged after every step.

1. **A low-memory base.** `qos/memory.h`: a constant for where physical low
   memory is seen, `0` everywhere for now, and a function from a physical
   low address to it. `Src/cpp/common/vga.cpp` (`0xB8000`, the BIOS data
   area's cursor) and `channels` (`screen.cpp`, `canvas.cpp`, `font.cpp`) use
   it. No change in behaviour. Build: `./compile.sh` in its steps (a basic
   header), with `channels` among the modules.
2. **The recursive slot to PML4 entry 510** (`RECURSIVE_SLOT` and the four
   addresses after it in `qos/kernel/paging.h`; `init` and `finish_space`
   use the constant). Frees entry 511 for QKernel. Build: `./build.sh
   kernel`. Test: the boot, a program that maps pages above 4GB
   (`bin/linux` with a dynamic program: its loader goes there).
3. **QKernel linked high, the low 4MB still in every space.** The core of
   the move; programs' spaces keep the low 4MB, so a missed low address
   still works and only the high mapping is tested:
   - `qkernel.ld`: `.entry` at `0x100000`, the rest at `KERNEL_BASE +` its
     load address with `AT(...)`; `--defsym=KERNEL_BASE=...` in
     `build_kernel` (`tools/build_lib.sh`), `0` for the 32-bit image.
   - `qkernel.asm`, `long_mode.inc`: `- KERNEL_BASE` on high symbols in
     32-bit code; the boot tables with PML4 entry 511 → a second PDPT whose
     entry 510 is the same directory; after `in_long_mode` an absolute jump
     to a label in `.text`, `RSP` and the BootInfo pointer as high aliases.
   - `-mcmodel=kernel` in `QOS_KERNEL64_FLAGS` (`tools/cxxflags.sh`); the
     link errors (`relocation truncated`) show the NASM stubs to change.
   - `paging.cpp`: `frame_of`, `kernel_space()`, `init`'s page
     protections on physical addresses (address minus `KERNEL_BASE`); a
     static high PDPT and directory over `low_tables`; `kernel_pml4`'s
     entry 511; `finish_space` copies it into every new space.
   - `smp.cpp`, `ap_start.asm`: the GDT base for the trampoline physical,
     `entry` read with `MOVSXD`, `BSP_STACK_TOP` the high alias.
   - The low-memory base of step 1 becomes `KERNEL_BASE` in 64-bit code.

   Build: `./compile.sh` in its steps (`cxxflags.sh`, the shared build
   functions). Test: the boot, `Output/qkernel.lst` at the high addresses,
   an exception from a program (its line, the program ended, QOS goes on),
   `-m 6144` (frames above 4GB).
4. **The low 4MB out of programs' spaces** (64-bit): `is_kernel_entry`
   without it, so `create_space` doesn't copy it and `destroy_space` /
   `count_user_pages` treat what is there as the program's. Anything still
   using a low address with a program's space active now faults: each
   fault's `CR2` and address (`Output/qkernel.lst`, a module's `.lst`)
   names it; fix those. Build: `./build.sh kernel`. Test: as step 3, plus
   module calls that touch the screen (`channels`: switching terminals with
   Alt+F*n*), the network (`probed`), the disk (`fs`), threads
   (`data/test/threadtest`), the Linux tests on the test disk
   (`tools/make_test_disk.sh`, `linux /data/test/linux_*`).
5. **`USER_START` lower in 64-bit** (`qos/kernel/paging.h`, the limits that
   follow from it: `limits::DEFAULTS.address_space`), and `bin/linux`'s page
   area from there (`Src/user/linux/memory.h`, `memory.cpp`'s bitsets
   from 0 already). Build: `./build.sh kernel linux`. Test: a static program
   linked at `0x200000` (`zig cc ... -Wl,--image-base=0x200000`, or lld's
   default), and the Linux tests again.
6. **Documents:** `Kernel.md` (paging, address spaces), `LongMode.md`
   (the entry), `BootFlow.md` (the memory map at runtime),
   `StartingCores.md` (the trampoline's block), `LinuxPrograms.md`
   ("Memory"), this file's K1 as built.
7. **The E-350**, flashed with the new image (only QOS's part), booted,
   `probed` reached, the Linux programs in `/data` run.

Claude Code still won't run after K1 alone: `bin/linux`'s image and heap
are in its way (below, L1-L3).

#### K1 as built (2026-12-20)

Steps 1 to 5 as above, in QEMU (KVM, 64-bit image):

- QKernel runs at `0xFFFFFFFF80100170` on (`Output/x86_64/qkernel.lst`);
  the boot lines still give where it was loaded ("QKernel at 0x00100000",
  "read-only 0x00100000..").
- Programs' spaces hold 4MB less of the kernel (`data/bin/pages`: 0x0B31
  kernel pages instead of 0x0F31); a write to address 0 now faults as not
  present (error code 6) instead of a protection fault (7).
- Run: `pages`, `threadtest`, `rlimtest`, the Linux tests (`linux_syscall`,
  `linux_glibc`), a dynamic musl program with a library of its own (its
  loader above 4GB), a static musl program linked at `0x200000`; the shell
  with typed commands, in the framebuffer and in VGA text mode (`-vga
  cirrus`: `channels` through `qos::low_memory`); `SMP=2`; `-m 6144`.
  `threadtest`'s "a thread left spinning in ring 3" fails when the test
  programs started with it hold every free core (a HEAVY thread with
  `IfUnmet::FAIL`); alone it passes.
- Found on the way: `frames` reserved QKernel's frames by its link
  addresses, so they were handed out and zeroed (now by its load address).
- Then the kernel area too (asked for after the first dump, 2026-12-20): at
  `0xFFFFFFFF'E0000000` (`paging::KERNEL_AREA_TOP` + the 32-bit image's
  addresses), its 56 static page tables under a directory of their own in
  PML4 entry 511 (the PDPT's entry 511, next to QKernel's 510). `map()`
  takes kernel pages there; directory indices are taken of the canonical
  48 bits. The APs' stack top is sign-extended like `ap_main`'s address;
  `modules::Module::base` stays 32 bits (only shown: `lsmod`, `probed`), the
  low half of the sign-extended address. `USER_END` stays `0xE0000000`.
  Programs' spaces now hold nothing of the kernel in the lower half
  (`memlayout.new.md`). Same tests, same results.
- Since: the kernel heap has a place of its own, `0xFFFFFFFF80400000` to
  `0xFFFFFFFFC0000000` (after the low 4MB, its page tables made as it grows),
  and the E-350 runs this image (step 7).
- Not done: the 32-bit image (built and run only in 64-bit).

### K2. A CR3 switch on every entry (as Linux's KPTI)

The kernel has its own space; a program's space holds only an entry area,
at a fixed address the program doesn't use (e.g. near the top), mapped in
both:

- the entry stubs of every vector, `SYSCALL` and `INT 0x80`, which load the
  kernel's CR3 and jump on, and load the program's again before
  `SYSRET`/`IRET`; `MOV CR3` acts at once, so the code doing it must be at
  the same address in both spaces;
- the IDT, GDT and TSS (the CPU reads them before any code runs);
- an entry stack per core, which the CPU pushes its frame onto; the stub
  moves to the kernel stack after the switch.

QKernel itself could then stay at 1MB. What has to change with it: the
program's memory is no longer visible during a call. For every system call
and module export with a buffer, one of:

- **K2a, copy:** the module call handler knows every buffer from the
  export's signature, so it copies them into kernel memory and back around
  the call; the modules don't change. The cost: one more copy of each
  buffer (a 64KB read, a frame for `/dev/fb0`).
- **K2b, map for the call:** the buffer's frames mapped into the kernel's
  space during the call, no copy; a mapping and unmapping per call, on the
  same core (QKernel has no TLB shootdown).
- **K2c, a kernel space per program** that also holds the program's pages:
  in-place access stays, but the kernel's part must then lie where the
  program doesn't: K1 again, with the switch on top.

The cost per entry: two CR3 writes, each flushing the TLB, unless the
processor has PCID (`CPUID.1:ECX` bit 17). The E-350 (Bobcat) is believed
not to have it: to check. Every timer tick on every AP pays it, every system
call and module call. Gives: the kernel's addresses out of programs' spaces
(only the entry area left), and no reading of the kernel through
Meltdown-like leaks.

## `bin/linux`'s own layout

Chosen (2026-12-20): L1, far away, by its link address, as PIC, at
`0x7F0000000000` ("bin/linux far away as built", below).

Either kernel option leaves `bin/linux`'s image (`0x8000000`) and its heap
(`0x10000000`..) in the Linux program's way. Options:

- **L1, `bin/linux` above 4GB** (64-bit): its image linked high, so built
  `-fPIC` or `-mcmodel=large`, and with it what is linked in statically
  (QOS's runtime, libposix, picolibc, libstdc++): a second build of those for
  it. Its heap above 4GB too: today QKernel places every program's heap
  (`program::HEAP_START`, `program.cpp`'s `load`), so a per-program heap
  base or range. `lib/` at `0xD0000000` and the thread stacks at
  `0xC0000000` stay out of a 375MB program's way.
- **L2, the Linux program in an address space of its own**, `bin/linux` in
  another: every Linux system call a switch between them (a message to a
  server) instead of a function call.
- **L3, leave it:** Linux programs within `0x400000`..`0x8000000`, as now;
  Claude Code's build doesn't run.

### `bin/linux` far away as built (2026-12-20)

- **QKernel, a general rule:** a program whose image lies above 4GB (only
  `bin/linux` is linked there) gets its heap right after its image (plus the
  random shift), as big as the low heap area (`Program::heap_limit`); it may
  map its own pages (`MAP_PAGES`) in all of the low range below the
  threads' stacks and above 4GB outside its heap's area (`program.cpp`:
  `is_far`, `is_room_for_pages`). The loader takes segments above 4GB
  (`in_user_range`); the program linker keeps a program's table addresses
  in words (`linker::detail::Object`).
- **`bin/linux`:** linked at `0x7F0000000000` as position-independent code
  with the program libraries built so (`build_pic_libraries`,
  `tools/build_lib.sh`: picolibc in `Output/x86_64/picolibc-pic-build`,
  `libposix_pic.a`, `libqosrt_pic.a`, `libpthread_pic.a`,
  `linux-libraries.ld`); `-Wl,--no-relax` (ld would make GOT loads 32-bit
  immediates). Its Linux program: `0x10000` to `0xC0000000`, and above 4GB
  up to `0x7F0000000000` (`memory::PAGES_END`, `HIGH_END`).
- **Found on the way:** a system call handed over to the boot processor
  brought its result back in 32 bits (`forwarded_calls`): `GROW_HEAP`'s
  address above 4GB was cut off. Now a word.
- **Run:** the Linux tests, the dynamic musl program, the program at
  `0x200000`, `threadtest`, `rlimtest` (QEMU). Claude Code's musl build
  (375MB from `0x200000`) loads and runs its start (`--version`, QEMU with
  AHCI, 2GB) and ends with "could not reserve address space for its
  JavaScript heap" (1343MB, then less, to 64MB), after `close_range` (436)
  and `mremap` (25), which `bin/linux` hasn't: the next step (anonymous
  reservations above 4GB, `mremap`).
- **Then (same day):** `bin/linux` has `mremap` and takes an `mmap` hint
  where it is free, as Linux does (Bun asks for its 1GB JavaScript heap
  at a place of its own; given its heap's memory instead it went astray).
  Claude Code now gets through its start to Bun's banner and stops at
  "failed to create the event loop: errno 38": `epoll_create1` (291).
- **Then:** epoll and eventfd (libposix's, `bin/linux`'s calls),
  `close_range`, `mincore` (Bun asks it whether the lowest pages are
  unmapped), `msync`: `claude --version` prints "2.1.353 (Claude Code)"
  and exits with 0 (QEMU, AHCI, 4GB).

## Open questions

- Settled: K1 with L1; `USER_START` in 64-bit is `0x10000` (as Linux's
  `mmap_min_addr`), the 32-bit image is unchanged.
- PCID on the E-350 (only for K2).
- What Claude Code needs in `bin/linux`: `LinuxPrograms.md`.
