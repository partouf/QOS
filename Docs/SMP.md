# Running on every core: plan

The way towards multitasking starts with the hardware, not with task
switching: first every processor (core) runs QKernel code and knows which
one it is, then the cores get work to do. Scheduling (tasks, preemption)
comes after this plan (built since: shared cores, `Cooperative.md`, and
threads, `Threads.md`). Each milestone below is small, ends in something
visible at boot, and leaves the system working if we stop there.

Status: milestones 1-3 done (2026-12-06), programs on the APs may grow their
heap: the APs start and reach `ap_main`, "CPUs: 0x04 of 0x04 started"
(`qos::smp`, `Src/cpp/kernel/processors/smp.cpp`, the trampoline
`Src/Root/ap_start.asm`); every core finds its own entry in the table
`qos::cpu` (`Src/cpp/kernel/processors/cpu.cpp`), one boot line per core. `./run.sh`
starts QEMU with 6 processors by default (`SMP=1 ./run.sh` for one).

## Where QOS stood before this plan

- Only the boot processor (BSP) ran. The other processors (application
  processors, APs) are waiting since the firmware started: in the
  "wait for SIPI" state, as the MP specification leaves them.
- The MADT (`qos::acpi::read_madt`, `qos/kernel/acpi.h`) lists the
  processors: `Processor { acpi_id, apic_id, enabled }`, up to
  `MAX_PROCESSORS` (256: the 8-bit APIC IDs). `apic::print_status()` prints how many ("0x04 CPUs").
- The BSP's local APIC is enabled (`apic::enable`), its ICR is used for the
  self-test interrupt (`send_self_interrupt`, shorthand "self"). Sending to
  another processor needs the destination in `LAPIC_ICR_HIGH` (APIC ID in
  bits 24-31) and the delivery modes INIT (`101b`) and STARTUP (`110b`) in
  bits 8-10 of `LAPIC_ICR_LOW`. Every core sees its own local APIC at the
  same physical address (`0xFEE00000`), mapped at `paging::LAPIC_PAGE` in
  every address space.
- Timing: `qos::pit` (channel 2 as a stopwatch, polled) and `apic::ticks()`
  (100 Hz, BSP only). The startup sequence needs 10 ms and 200 µs waits.
- QKernel's state lives in one copy: GDT and TSS (`gdt.cpp`; `ltr` marks the
  TSS busy, so a second core can't load the same one), IDT (`idt.cpp`,
  `idt::init` fills and loads it), paging (`paging::init`: CR3, `CR4.PAE` in a
  PAE build, then `CR0.PG | CR0.WP`), the BSP's stack at `0x9FC00` and below.
- The first 4MB are mapped 1:1, so code below 1MB is reachable with paging
  on. The frame allocator never hands out memory below 1MB.
- Nothing in QKernel was safe against a second processor. Since then
  (milestone 3): the screen (`screen::Line`), COM1 (`serial_port`), the module
  `ata` and the event system have locks. `frames`, `stacks` and the programs
  have them too. Without: `paging` (needs none, below) and the module registry
  (`symbols`: only the boot processor changes it).

## What the machine reports

| | QEMU `-smp 4` (KVM) |
|---|---|
| MADT processors | 4, all enabled |
| APIC IDs | 0..3 (confirmed: CPU 1-3 have APIC IDs 1-3) |
| BSP | APIC ID 0 (`IA32_APIC_BASE` bit 8) |

`./run.sh` starts QEMU with 6 processors (`SMP=N ./run.sh` for another
count). With one processor nothing is woken.

## Milestones

| # | Goal | Visible result | Changes for the rest |
|---|---|---|---|
| 1 (done) | The APs start and reach C++ | "CPUs: 0x04 of 0x04 started" | none: the APs halt afterwards |
| 2 (done) | Every core knows which one it is | the BSP prints one line per core: number, APIC ID, its stack | a per-CPU table; exceptions on an AP say which CPU |
| 3 (done) | Code runs on all cores | every core runs a piece of work and prints its own line, without the lines mixing | a screen lock; `cpu::run_on` |

After that (another plan): each core its own LAPIC timer, interprocessor
interrupts as a service, locks for the shared kernel state, then tasks and
scheduling per core.

## Steps

1. **The APs start** (milestone 1)
    - The trampoline `Src/Root/ap_start.asm`: a flat binary assembled for
      `ORG 0x8000`, built into QKernel (`incbin` in `qkernel.asm`) and
      copied to `0x8000` before the APs are woken. A SIPI starts an AP in
      real mode at `vector * 0x1000` with CS = `vector << 8`, IP = 0, so the
      page at `0x8000` is vector `0x08`. Nothing else uses that page once
      QKernel runs (`OFFSET_IDT` in `globals.inc` is a leftover).
    - In the trampoline: `cli`; `lgdt` with a 32-bit base (`o32` prefix: the
      kernel's GDT lives above 1MB, and a 16-bit `lgdt` only takes 24 bits
      of base); `CR0.PE`; a far jump to its 32-bit part with selector `0x08`;
      the data and stack segments as QKernel uses them (`0x20`, `0x10`);
      `CR3` = the kernel's page directory; `CR0.PG | CR0.WP`; ESP = the stack
      the BSP prepared; a call to `ap_main(cpu)`.
    - The BSP writes what the AP needs into a small block at the end of the
      trampoline page before each wake-up: the GDTR (limit and base), CR3,
      the stack top, the CPU number and `ap_main`'s address. The APs start
      one after another, so one block is enough.
    - The stack: `stacks::allocate` (4 pages with a guard page, in the
      shared kernel area, above `0x90000` as the stack segment requires).
    - Waking (BSP, for every enabled MADT processor other than itself):
      INIT (ICR, level assert), wait 10 ms; STARTUP with vector `0x08`, wait
      200 µs; STARTUP once more (the specification sends it twice; an AP
      that started already ignores the second). Then wait up to 100 ms for
      the AP to set its "started" flag.
    - `ap_main` sets the flag and halts (`cli; hlt` in a loop).
    - `kernel_main` calls it after the APIC and timer lines; boot line
      "CPUs: 0x04 of 0x04 started" (with one processor: "CPUs: 0x01 of 0x01
      started", no wake-up at all).
    - Done: `apic::send_init`/`send_startup` (ICR with the destination in
      `LAPIC_ICR_HIGH`); the block at `0x8F00` (`ApStartBlock`, GDTR taken
      with `sgdt`, CR3, stack top, CPU number, `ap_main`, progress byte);
      the second STARTUP only goes out if the AP hasn't moved yet. Tested
      with `-smp 1`, `2` and `4` under KVM and `-smp 4` under TCG: QEMU's
      `info registers -a` shows CPUs 1-3 halted in `ap_main`, each on its
      own stack (`0xE0004FFC`, `0xE0009FFC`, `0xE000EFFC`). An AP that gets
      no STARTUP (a temporary test) is reported as "CPU 0x02 (APIC 0x02):
      didn't start, got to step 0x00" and the boot goes on. An AP that
      faults in the trampoline would triple-fault, and with `-no-reboot`
      that ends the whole QEMU: the progress byte only helps for one that
      hangs.
2. **Knowing which core** (milestone 2)
    - `qos::cpu` (`Src/cpp/kernel/processors/cpu.cpp`, `qos/kernel/cpu.h`): a
      `Cpu` per processor (number, APIC ID, started, stack,
      later more), number 0 = the BSP.
    - `cpu::current()`: the entry of the core that calls it, found through
      its number in its own GDT: the limit of an entry that is never loaded
      (`gdt::PROCESSOR`), read with `LSL` (`gdt::processor_number`). Until
      2026-12-16 through its LAPIC ID: simple, but every system and module
      call asks several times, and under KVM each read of the APIC leaves
      the virtual machine: 100,000 cycles for a module call, now 770.
    - On the AP, in `ap_main`: load the kernel's IDT (`idt::load()`, a new
      function: `lidt` without filling the table again), enable its local
      APIC (SVR, the spurious vector, TPR 0), fill in its entry (APIC ID,
      `started`).
    - The exception line says on which CPU it happened (QKernel's handler
      asks `cpu::current()`; stage 2 stays as it is).
    - The BSP prints the table: "CPU 0x01: APIC 0x01, stack 0xE00..., running".
    - Done: `qos::cpu` (`qos/kernel/cpu.h`): `Cpu { number, apic_id,
      state, stack_top }`, `add`, `current`, `count`, `get`, `print_table`,
      `print_current`. `qos::smp` adds the BSP as CPU 0 (`RUNNING`, stack
      top `0x9FC00`) and each AP before waking it (`STARTING`); the AP, in
      `ap_main`, runs `idt::load()` and `apic::enable()`, then sets its
      state to `RUNNING` if `current()` returns its own entry, else
      `WRONG_ENTRY`; the BSP waits until the state is no longer `STARTING`
      (`NOT_STARTED` after 100 ms). The exception line ends with
      `CPU 02` through `idt::set_exception_hooks` (a hook in the shared
      `idt.cpp`; stage 2 sets none). Found on the way: `apic::enable` wrote
      the LVT entries before it set SVR's enable bit; while the local APIC
      is software-disabled every LVT stays masked, which the BSP never
      showed (its BIOS had enabled it) but an AP after INIT did (QEMU
      `info lapic`: LVTERR masked). SVR is now written first. Tested with
      `-smp 1`, `2`, `4` under KVM and `4` under TCG; `info lapic` on CPUs
      0, 1 and 3 is the same (enabled, spurious vector `0xFF`, LVTERR
      `0x31` unmasked, LINT0 masked); a temporary `ud2` on CPU 2 printed
      `EXCEPTION 06 #UD ... CPU 02` (running into the BSP's next line: the
      screen lock is milestone 3; the exception also leaves `vga_attr` red
      for the BSP's output).
3. **Code on all cores** (milestone 3)
    - A spinlock (`qos::SpinLock`, `xchg` in a loop with `pause`) and a
      screen lock around QKernel's printing, so that a line from one core
      can't be cut by another's.
    - Done so far: `qos::SpinLock` (`qos/spinlock.h`,
      `Src/cpp/common/spinlock.cpp`, also linked into every module; `lock`,
      `try_lock`, `unlock`; `SpinLock::Hold` switches interrupts off, then
      takes it). Tested with a shared counter on 4 cores (temporary): exact
      with the lock, about three quarters of the increments lost without. The
      screen lock `qos::screen::Line` (`qos/kernel/screen.h`,
      `Src/cpp/kernel/devices/screen.cpp`): held for a whole line, re-entrant on the
      processor that holds it (owner = its number, plus a depth), interrupts
      off while held; used by `print_status`, `cpu::print_table`, the "didn't
      start" line. `screen::take_for_halt_line`/`release_after_halt_line` for
      the lines a processor prints before halting (the exception line through
      `idt::set_exception_hooks`, the "UNEXPECTED IRQ" line): wait a short
      while for the screen, print anyway if it doesn't come, release it
      completely afterwards (the Lines the halting processor had open too).
      The exception line now ends with a newline and restores `vga_attr`. COM1
      has a lock of its own, apart from the screen (`qos::serial_port`,
      `qos/kernel/serial_port.h`): the screen copy (`uart::put`) goes to
      `serial_port::buffer`; inside a `Line` into a line buffer of the screen
      holder, moved into the shared buffer as a whole when the Line ends and
      sent under the port lock after the screen is released (a slow UART
      doesn't hold the screen); outside a Line out at once. The module
      `serial` holds the same lock (through
      `module_api::Environment::serial_port_lock`) around `init` and each
      `write`. Tested (temporary): the APs print 100 slow lines each while the
      BSP boots and `mods/startup` writes 10 long lines with `serial::write`:
      all 300 AP lines and all 10 module lines whole on COM1 (a first version
      with only the shared buffer let the BSP send an AP's half-written line:
      3 lines cut). Output without a `Line` (the BSP's boot lines, program
      output) can still be cut by the APs' lines. The module `ata` is safe on
      several processors (inside the module: a cache lock and a lock per ATA
      channel, see `Modules.md`; no lock around a module, ever).
      `SpinLock::HoldKeepingInterrupts` for long holds that no interrupt
      handler takes. Its `events::publish` still relies on the event system,
      which has a lock of its own since (`SpinLock::Hold` around the tables,
      see `Kernel.md`). The module flag `REENTRANT` is gone (`ModuleInfo`
      version 5): there is no lock around a module that it could switch off.
    - Done: `cpu::run_on`, and programs run on the APs. `qos::cpu`:
      `claim_idle()` (an AP that runs and has no work, idle -> claimed,
      atomically), `run_on(core, function, argument)` (assigned, then an IPI
      on `apic::WAKE_VECTOR` `0x33`, `apic::send_ipi`), `is_done`, `release`;
      each AP's `ap_main` ends in `cpu::serve` (`cli`, look for work, `sti;
      hlt`). `programs::run` (only on the boot processor) takes a mandatory
      `programs::IfNoFreeCore`: `DONT_RUN` (done: `FAILED` when no AP is free)
      or `WAIT` (see below). The kernel stays on the BSP; with `SMP=1` no
      program runs. Per processor now: a GDT with its TSS, `usermode`'s kernel
      stack and return point, `program::current()`. `EVENT_WAIT` polled then,
      resting in between (an AP gets no timer or keyboard interrupt); now the
      event wakes it (`Docs/Kernel.md`, Events). One
      program at a time (`run` waits for it with `sti; hlt`), so frames and
      paging need no lock yet. Tested: the boot's programs and `bin/typing`
      with keys on CPU 1 (KVM, TCG), `fstest` 14/14 and `evtest` 33/33 (twice)
      on CPU 1, `SMP=1`: "no free processor to run on" for each program.
    - Then `run` stopped waiting: it returns the program's number at once;
      several programs run at the same time (the boot's `motd`, `ls` and
      `typing` on CPUs 1-3). The AP, when its program exits, does
      `program::end` (events released, `ENDED` with the exit code in
      `data[0]`), prints "exited with" and is free again (`cpu::serve`: the
      work state goes back to idle; `is_done`/`DONE` are gone). The memory
      (`program::free_memory`) is freed by the BSP at its next `run`, so
      frames and page tables are still only touched by the BSP (no program
      grows its heap yet: that would allocate frames on its AP). A program
      list (16 entries then; now it grows) keeps name, CPU, state and exit code; a finished
      entry keeps its exit code until reused. Program output takes a
      `screen::Line` (`debug::print`, the `DEBUG_PRINT` system call; `out()`
      is buffered by line), and so do QKernel's lines that can come while
      programs run (`programs::run`'s messages, the last "timer" line).
      Tested: `fstest` 14/14 and `evtest` 33/33 at the same time on CPUs 1
      and 2 (`typing` on 3), a 4th program "no free processor to run on",
      `SMP=1`: none runs. `channels` has a table lock since (connections are
      only changed before their program runs and after it ended). `fs` is safe since (`QosFs`: a sector buffer per operation, a write lock; see `Modules.md`).
    - `WAIT`: `claim_idle_waiting()` (`programs/detail/starting.cpp`) waits on the BSP,
      carrying out the programs' system calls meanwhile until an AP is free;
      an AP that becomes free wakes the BSP with an IPI on `apic::WAKE_VECTOR`
      (was `WORK_VECTOR`: it wakes either way now), so it doesn't wait for the
      next tick. Without any AP it returns at once ("no processor runs
      programs"). Tested with all three boot programs on `WAIT` (temporary):
      `SMP=3` runs `motd` and `ls` on CPUs 1 and 2 and `typing` on CPU 1 once
      `motd` exited, `SMP=2` all three one after another on CPU 1, `SMP=1`
      none. `mods/startup` uses both.
    - The prime test (temporary, in `mods/startup`; not kept): `bin/primes
      FROM TO` counts the primes in a range, writes "primes FROM-TO: N" to
      `out()` and exits with N. `startup` subscribed to `programs::TOPIC`,
      started 2-1000000, 1000001-2000000, 2000001-3000000 and, as the
      check, 2-3000000 with `WAIT`, each with `out()` led to its own file
      (`etc/primes1.txt` .. `etc/primes4.txt`: data files of one byte, so
      each has a sector to write into; QOS couldn't create files then), took
      the counts from the `ENDED` events (`data[0]`), printed "primes:
      78498 + 70435 + 67883 = 216816, whole range 216816: ok" and ran `cat`
      on the four files. With 4 processors the three parts ran at once on
      CPUs 1-3 (0x91 ticks in all), with 2 one after another on CPU 1
      (0xCF). To run it again, put the test back into `startup` (it needs
      `libevents.so` and `libdebug.so` in its `LINK_EXTRA`). Milestone 3
      is done.
    - Heap growth on the APs (`GROW_HEAP` ran on the program's AP then; now
      the boot processor carries it out): the frame allocator has a lock
      (`frames::allocate`/`free`, a `SpinLock::Hold` only around the bitmap),
      and so does the stack area (`stacks::allocate` reserves its slot under a
      lock, maps it after). Paging needs none: a program's space is changed by
      one processor at a time, and the kernel's part only gets table entries,
      never directory entries (see `qos/kernel/paging.h`; no TLB shootdown
      yet). `data/test/heaptest PAGES [MARK]` grows its heap a page at a time
      and checks every page; it starts at the TSC's next 2^32 boundary, so
      copies started together grow at the same time. Tested (temporary): three
      `heaptest 9000` at once on CPUs 1-3: 0 wrong pages (twice); without the
      frame lock 176, 152 and 122 wrong (two programs given the same frame).
      Three more with `WAIT` after them (54000 pages in all, 32394 frames
      free): all fine, so the BSP gives the frames back. Tested (temporary)
      with 4 cores printing 20 lines each at once, every line in pieces with a
      pause in between: with `Line` all 80 intact and interleaved between the
      cores; without, lines mixed and lost. A `ud2` on CPU 2 inside its
      `Line`: the exception line on its own line, the other cores print all
      their lines, the boot goes on in normal colours.
    - `cpu::run_on(cpu, function)`: the function goes into the core's entry,
      then an IPI with a vector of its own (in the LAPIC range `0x30`-`0x3F`)
      wakes it from `hlt`. The AP waits with `sti; hlt` (only that vector
      reaches it: the I/O APIC sends IRQs to the BSP only), runs the
      function, marks it done and halts again.
    - The test: every core counts the primes in its own range of numbers and
      prints "CPU 0x02: 0x... primes from 0x... to 0x..."; the BSP waits for
      all and prints the total, which must match a run on one core.

## How milestone 1 works

New to this? `Docs/StartingCores.md` explains it from scratch.

What the boot processor (BSP) and each application processor (AP) do,
and how they hand over through the parameter block at `0x8F00`:

```mermaid
sequenceDiagram
    autonumber
    participant KM as kernel_main (BSP)
    participant SMP as qos::smp (BSP)
    participant MEM as 0x8000 trampoline<br/>0x8F00 parameter block
    participant LAPIC as BSP's local APIC
    participant AP as AP (CPU 1..3)

    KM->>SMP: start_application_processors()
    SMP->>MEM: copy ap_start.asm (embedded in QKernel) to 0x8000
    SMP->>MEM: sgdt → GDTR, read CR3, CR4, EFER → block

    loop every enabled processor in the MADT except the BSP
        SMP->>SMP: stacks::allocate(4 pages)
        SMP->>MEM: stack top, CPU number, &ap_main, progress = 0
        SMP->>LAPIC: send_init(apic_id)
        LAPIC-->>AP: INIT
        SMP->>SMP: wait 10 ms (PIT)
        SMP->>LAPIC: send_startup(apic_id, 0x08)
        LAPIC-->>AP: STARTUP: start in real mode at 0x8000
        SMP->>SMP: wait 200 µs, 2nd STARTUP if the AP hasn't moved

        Note over AP,MEM: ap_start.asm writes its progress into the block
        AP->>MEM: step 1: real mode, o32 lgdt [GDTR]
        AP->>AP: CR0.PE, far jmp 0x08 (32-bit)
        AP->>MEM: step 2: protected mode, segments 0x20 / 0x10
        AP->>AP: CR4, EFER, CR3, CR0.PG | WP
        AP->>MEM: step 3: paging on
        AP->>AP: ESP = stack top, EAX = CPU number
        AP->>MEM: step 4: call ap_main(cpu)
        AP->>SMP: its entry's state = RUNNING
        AP->>AP: cpu::serve: waits for work

        SMP->>SMP: poll its state up to 10 × 10 ms
        alt the AP didn't arrive
            SMP->>KM: "APIC 0x02: didn't start, got to step 0x.."
        end
    end

    KM->>SMP: print_status()
    SMP->>KM: "CPUs: 0x04 of 0x04 started"
```

The parts it consists of:

```mermaid
flowchart LR
    subgraph build ["Build (tools/build_lib.sh, build_kernel)"]
        ASM["Src/Root/ap_start.asm<br/>the trampoline, ORG 0x8000"] -->|nasm| BIN["Output/ap_start.bin"]
        BIN -->|INCBIN| QA["Src/Root/qkernel.asm<br/>ap_start_code … ap_start_code_end"]
    end

    subgraph kernel ["QKernel"]
        KMAIN["kernel_main.cpp<br/>start_application_processors()<br/>print_status()"] --> SMPC["smp.cpp / qos/kernel/smp.h<br/>ApStartBlock, ap_main,<br/>start_processor"]
        SMPC --> APIC["apic.cpp<br/>send_init, send_startup<br/>(ICR_HIGH = APIC ID)"]
        SMPC --> PIT["pit<br/>10 ms / 200 µs waits"]
        SMPC --> STK["stacks<br/>one stack per AP"]
        SMPC --> MADT["acpi MADT<br/>processors, APIC IDs"]
    end

    QA --> SMPC
    RUN["run.sh<br/>-smp $SMP (default 6)"] -.-> kernel
```

### start_processor in detail

`start_processor(apic_id)` (`Src/cpp/kernel/processors/smp.cpp`) wakes one AP.
The caller (`start_application_processors`) has already copied the
trampoline to `0x8000` and put the GDTR and CR3 into the block; it prints
the "didn't start" line when this returns false.

```mermaid
flowchart TD
    START(["start_processor(apic_id)"]) --> STACK{"stacks::allocate(4 pages)<br/>a stack with a guard page"}
    STACK -- "no frames or slots" --> FAIL(["return false"])
    STACK -- ok --> FILL["fill the block at 0x8F00:<br/>stack_top, cpu, entry = &ap_main,<br/>progress = 0"]
    FILL --> INIT["apic::send_init(apic_id)<br/>ICR_HIGH = APIC ID, ICR_LOW = INIT + assert<br/>wait until the APIC has sent it"]
    INIT --> W10["wait 10 ms<br/>(PIT count 11932, polled)"]
    W10 --> SIPI1["apic::send_startup(apic_id, 0x08)<br/>the AP starts in real mode at 0x8000"]
    SIPI1 --> W200["wait 200 µs<br/>(PIT count 239)"]
    W200 --> MOVED{"its state RUNNING,<br/>or progress not 0?"}
    MOVED -- "no: it hasn't moved" --> SIPI2["send_startup once more<br/>(the specification sends two)"]
    MOVED -- yes --> POLL
    SIPI2 --> POLL{"its state RUNNING?"}
    POLL -- "not yet, fewer than 10 waits" --> W10B["wait 10 ms"]
    W10B --> POLL
    POLL -- "yes" --> OK(["return true"])
    POLL -- "no, after 10 waits (100 ms)" --> LATE(["return false<br/>the caller prints how far it got<br/>(progress 0-4)"])
```

In the meantime, on the AP: the trampoline writes progress 1 (real mode),
2 (protected mode), 3 (paging), 4 (calling `ap_main`), and `ap_main`
sets its entry's state. An AP that doesn't arrive keeps its stack: it
could still start later and use it.

## Memory used

| Where | What |
|---|---|
| `0x8000`-`0x8FFF` | the trampoline and the block the BSP fills in before each wake-up |
| `qos::stacks` area (`0xE0000000`..., in the 64-bit image `0xFFFFFFFFE0000000`...) | one kernel stack per AP |
| QKernel's `.bss`, the kernel heap | the boot processor's `cpu::Cpu`; the others' |

## Testing

| Milestone | How |
|---|---|
| 1 | `-smp 1`, `-smp 2`, `-smp 4`: the boot line counts them; the boot goes on as before |
| 2 | the table: APIC IDs as the MADT says, every AP on its own stack; a deliberate fault on an AP (temporary) shows its CPU number |
| 3 | the prime counts per core add up to the count of a single core; lines don't mix; `-smp 1` still works |

Every milestone also: IDE, `--ahci` and `--memdisk` boot, `evtest`, `fstest`.

## Risks and open questions

- **Real mode `lgdt`** takes a 24-bit base without the `o32` prefix: the GDT
  above 1MB would be loaded from the wrong address and the AP triple-faults
  silently. Test it first with `-smp 2` and gdb if the "started" flag
  doesn't come.
- **A failing AP is hard to see**: it has no screen of its own until it
  reaches C++. The trampoline can write a progress byte into its block, so
  the BSP can say how far it got ("CPU 1: stopped at step 3").
- **KVM vs. TCG**: KVM runs the real startup sequence on the host's cores; a
  test under TCG (QEMU by hand, without `-enable-kvm`) too, since its timing
  differs.
- **Shared state**: everything the APs share has a lock of its own (the
  screen, COM1, events, frames, stacks, and in the modules `ata`, `fs`,
  `channels`); paging needs none (see above). Still open: TLB shootdown
  when the kernel's part is unmapped while APs use it.
- **Ring 3 on an AP**: done, with a TSS and `ESP0` per CPU.
- **No maximum of QKernel's own** (it was 8): everything kept per processor is
  in its `cpu::Cpu` (its GDT and TSS too), the boot processor's static, the
  others' from the kernel heap as they are added; a shared core's tasks
  only as it gets them (a table that grows). What limits it: 8-bit APIC IDs (255 processors; more
  need x2APIC), and the 8MB for kernel stacks (about 200).
