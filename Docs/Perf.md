# Performance counters: plan

Every modern x86 core has counters that the hardware increments by itself:
instructions retired, clock cycles, cache misses, mispredicted branches.
Reading one costs a few cycles (`rdpmc`). With them QOS can measure what
code really costs, instead of guessing. Examples: is a system call cheaper
than a module call, and how long does an interrupt take to reach its
handler? For an RTOS the second question matters most: the worst-case
latencies have to be measured.

Status: milestones 1 and 2 done (2026-12-07): `cpu::run_on_all` (QKernel's
module `cpus`) and the module `perf`, which switches the counters on on every
core, Intel's and AMD's (tested in QEMU on the i7-8700K and on the E-350;
`Modules.md`). Milestone 3 too: programs read them
(`qos/runtime/perf_counters.h`, `PerfCounters`; the plan's inline
`perf::read()` in the module's header became the runtime's, since interface
headers are declarations only) and `data/test/perftest` (on the test disk,
`tools/make_test_disk.sh`) measures, in QEMU on the i7-8700K: a module call
(`testmod::add`) costs 280 instructions and about 730 cycles (0.17 µs), the
system call `CLOCK` 401 instructions and 780 cycles (0.18 µs); the system call
`PROGRAM` 125 instructions but 5.2 µs, and reading the counters 10.9 µs: both
left the virtual machine then (`cpu::current()`'s local APIC read; KVM
intercepting `rdpmc`), which only real hardware can show without. Since
2026-12-16 `cpu::current()` takes the processor's number from its GDT, so
system calls no longer read the APIC (not measured again here).
Milestone 4 (2026-12-22): `perf::claim(selection)` and `perf::release`
(below, "Choosing events", as built) and, on them, `perf_event_open` for
Linux programs (`bin/linux`, `LinuxPrograms.md`); and counting another
program, `data/bin/perfstat` (`perf::claim_all`, `read_all`).

## Decisions for you

Each comes with a recommendation; nothing below depends on deciding them
today, except the first one before milestone 2.

1. **Should `./run.sh` give QEMU `-cpu host,+invtsc` by default?** QEMU only
   gives the guest a PMU (performance monitoring unit) with `-cpu host`. Its
   default CPU model has none, so the module would only print "no counters".
   `+invtsc` also marks the TSC as invariant, which the clock reports
   (`Kernel.md`, Time). It changes some boot lines ("NX yes"), so `Running.md`
   needs updating. *Decided: `./run.sh` gives `-cpu host` (`CPU=qemu64
   ./run.sh` for another model), without `+invtsc`.*
2. **Should programs be allowed to read the counters (`CR4.PCE`)?** Then a
   program can measure itself with `rdpmc` without entering the kernel.
   The cost: a program can time things very precisely, which is a known
   way to learn about other programs (side channels). Linux allows it
   by default for a program's own counters.
   *Decided: yes; it can become a setting later.*
3. **Intel and AMD.** Decided: both, behind one interface. This PC is
   Intel (i7-8700K); the AMD E-350 (family 14h), which QOS runs on and
   which can be reached over the network (`sbin/probed`), is AMD, so both
   can be tested. On anything else the module says "no counters" and
   loads anyway.
4. **Counters for each core or for each program?** The counters belong to a
   core. On a core of its own one program runs (on a shared core,
   `Cooperative.md`, the counters count all its programs: a switch doesn't
   save them), so the core's counters are the program's counters, but only
   while it runs alone there. When a core runs several tasks (scheduling), the
   counters must be saved and restored on each switch. *Recommendation: for
   each core now; for each program later, together with scheduling.*

## Why a module, plus one kernel function

The counters live in a module `perf` (`Src/modules/perf/`, interface
`qos/modules/perf.h`), not in QKernel:

- modules run in ring 0, so they can write MSRs and `CR4` themselves
- it is optional and specific to a CPU (Intel, a real or virtual PMU): a
  module that finds nothing can say so and stay out of the way, and an AMD
  module can replace it later
- QKernel stays small

The module can't do one thing on its own: **set up every core**. A
module's `init` runs on the boot processor, but each core has its own
counters and its own `CR4`. So QKernel gets one general function: run a
function on every core and wait until all have done it. Linux calls
this `smp_call_function`. It isn't specific to the counters: TLB
shootdown (see `SMP.md`, risks) and the per-core timers need the same
thing.

## What the hardware has

Intel's architectural performance monitoring, found with CPUID leaf `0xA`:

- `EAX`: version (bits 0-7; 4 on the i7-8700K), number of general counters
  (bits 8-15; 4 with Hyper-Threading, 8 without), their width (bits
  16-23; 48), how many bits `EBX` has (bits 24-31)
- `EBX`: a 1 bit means that architectural event is **not** there
- `EDX`: number of fixed counters (bits 0-4; 3), their width (bits 5-12)

Three **fixed counters**, each counting one thing:

| Counter | Counts | MSR | `rdpmc` ECX |
|---|---|---|---|
| fixed 0 | instructions retired | `IA32_FIXED_CTR0` `0x309` | `0x40000000` |
| fixed 1 | core cycles (changes with the clock speed) | `IA32_FIXED_CTR1` `0x30A` | `0x40000001` |
| fixed 2 | reference cycles (the TSC's rate) | `IA32_FIXED_CTR2` `0x30B` | `0x40000002` |

**General counters** `IA32_PMC0..n` (`0xC1`..., `rdpmc` ECX = n) count the
event chosen in their `IA32_PERFEVTSEL0..n` (`0x186`...): event number in
bits 0-7, unit mask in bits 8-15, count in ring 3 (bit 16, `USR`), in
ring 0 (bit 17, `OS`), enable (bit 22, `EN`). The architectural events
(the same on every Intel CPU that has them):

| Event | Number / unit mask |
|---|---|
| core cycles | `0x3C` / `0x00` |
| instructions retired | `0xC0` / `0x00` |
| reference cycles | `0x3C` / `0x01` |
| last-level cache references | `0x2E` / `0x4F` |
| last-level cache misses | `0x2E` / `0x41` |
| branch instructions retired | `0xC4` / `0x00` |
| branch mispredictions retired | `0xC5` / `0x00` |

Switching on:

- `IA32_FIXED_CTR_CTRL` (`0x38D`): 4 bits per fixed counter: count in
  ring 0 (bit 0), ring 3 (bit 1), interrupt on overflow (bit 3). `0x333`
  counts all three in both rings, without interrupts.
- `IA32_PERF_GLOBAL_CTRL` (`0x38F`, version 2 and up): the master switch,
  bit n for general counter n, bits 32-34 for the fixed counters.
- `CR4.PCE` (bit 8): `rdpmc` allowed in ring 3.

AMD (family 10h to 16h, the E-350 is 14h; also on later families, which
have two more): **4 general counters, no fixed ones**, no global switch.
`PerfEvtSel0..3` in MSRs `C0010000`..`C0010003` with the same layout as
Intel's for what is used here (event in bits 0-7, unit mask 8-15, `USR`
16, `OS` 17, enable 22); the counters `PerfCtr0..3` in `C0010004`..
`C0010007`, 48 bits, read with `rdpmc` ECX = n. The events have other
numbers (AMD's BKDG for family 14h; to verify on the E-350): processor
cycles not halted `0x76`, instructions retired `0xC0`, branches retired
`0xC2`, mispredicted branches retired `0xC3`. Without fixed counters,
"instructions, cycles" take two of the four; reference cycles are the
TSC (invariant on the E-350: CPUID `80000007` EDX bit 8).

48-bit counters at 3.7 GHz overflow after about 21 hours: no overflow
interrupt is needed to measure something short; a long measurement takes
the difference modulo 2^48.

## Clocks: the TSC to time things, the HPET as the reference

Measured on the E-350 (`Docs/references/e350/qos/hpet.txt`):

- **The TSC** (1.6 GHz there, invariant: the same rate in every P-state
  and on both cores) costs a few dozen cycles to read with `rdtsc`: the
  clock for timing code.
- **The HPET** (14.318 MHz, a 32-bit counter there: it wraps every 300 s;
  the BIOS leaves it stopped) costs about **1 µs per read** (1600 cycles;
  the local APIC 0.15 µs), more than much of what one would measure. Not
  for timing code, but:
    - **the reference** to measure the TSC and the APIC timer against at
      boot, finer than the PIT's 10 ms (QKernel does that now, `apic::
      start_timer`), and the clock on machines whose TSC isn't invariant;
      some newer PCs have no PIT at all;
    - **a source of interrupts at known moments** for the latency
      measurements of milestone 5: its three timers can each send an
      interrupt straight to any core as a message (FSB/MSI delivery, all
      three can on the E-350), so the time from the interrupt's moment
      (the comparator) to the handler can be measured with the TSC.

## Milestones

Each one is small, ends in something visible at boot, and leaves the
system working if we stop there.

1. **Run a function on every core** (QKernel). See below.
2. **The module `perf` switches the fixed counters on** on every core;
   one boot line.
3. **Programs read them**: `perf::read()` with `rdpmc`, and `data/test/perftest`
   measures what things cost.
4. **Choosing events** for the general counters (cache misses, branch
   mispredictions) through an export.
5. Later, with scheduling: counters for each program (saved and restored
   on a switch), and the RTOS latency measurements (interrupt to
   handler, event published to the waiting program woken), with the
   HPET's timers as the interrupts at known moments (see Clocks above).
6. The HPET as QKernel's reference clock: calibrating the TSC and the APIC
   timer against it when the ACPI table `HPET` is there (the PIT
   otherwise).

## Steps

1. **`cpu::run_on_all(function, argument)`** (QKernel, `cpu.cpp`;
   exported to modules as `MODULES_ONLY`, in QKernel's module `modules`
   or a new one, `cpus`)
    - Runs `function(argument)` on the calling core, then sends every
      other running core an IPI on a new vector `apic::CALL_VECTOR`
      (`0x34`, next to `WAKE_VECTOR`), and waits until each has run it
      (a counter that every core increments when done).
    - The handler runs the function with interrupts off, on whatever
      that core was doing: idle in `cpu::serve`, or a program in ring 3
      (that is the difference from `cpu::run_on`, which only reaches an
      idle AP).
    - One call at a time (a lock): two cores calling it at once, each
      waiting with interrupts off for the other, would never finish.
    - **Fixed since:** `EVENT_WAIT` on an AP polled with interrupts off
      (system calls run with `IF = 0`), for up to 30 s in `data/test/typing`. An
      IPI waits that long. The wait loop must allow interrupts (`sti;
      pause; cli`): nothing else reaches an AP anyway.
    - Visible: a temporary test in `mods/startup` that runs a function
      printing "CPU n" on every core, once with all APs idle and once with
      `data/test/typing` waiting on one of them.
2. **The module `perf`**
    - `init`: on Intel CPUID leaf `0xA` (version at least 2, at least 3 fixed
      counters); on AMD family 10h and later the 4 counters, two of them
      set to cycles not halted and instructions retired (the rest of this
      step is Intel's; AMD's has no `IA32_FIXED_CTR_CTRL` or global
      switch); else the line "perf: no counters" and nothing else.
      Then `cpu::run_on_all` with a function that writes
      `IA32_FIXED_CTR_CTRL = 0x333`, sets the fixed counters' bits in
      `IA32_PERF_GLOBAL_CTRL` and sets `CR4.PCE`.
    - Boot line: `perf: Intel v4, 4 counters x 48 bits, 3 fixed x 48 bits, on
      6 of 6 cores`.
    - Export `perf::info()`: what CPUID reported.
    - A `#GP` from `wrmsr` (an MSR that isn't there) would halt the core:
      only write what CPUID promised.
3. **Reading, and `data/test/perftest`**
    - `qos/modules/perf.h`: `struct Counts { instructions, cycles,
      reference_cycles }` and an inline `perf::read()` with three
      `rdpmc`s (no module call: the header's inline code runs in the
      program).
    - `data/test/perftest` measures a million times each, and prints cycles and
      instructions per call:
        - an empty loop (the cost of measuring)
        - an empty system call (a temporary one, or `EVENT_RECEIVE` on an
          empty mailbox)
        - a module call (`testmod::add`)
        - reading the clock in the kernel (the system call `CLOCK`)
          (`Kernel.md`, Time)
    - This answers the question from the time discussion: system call or
      module call, which is faster, and by how much.
4. **Choosing events** (built, 2026-12-22)
    - Planned: `perf::select(counter, event, unit_mask)`, writing
      `IA32_PERFEVTSELn` on the calling core.
    - Built instead: `perf::claim(selection)`, open to programs. The
      selection is the event select register's value (event, unit mask,
      rings, edge, invert, counter mask; AMD's event bits 8-11), the
      module sets the enable bit itself and never the interrupt. It runs
      on the caller's core (a module call), so it sets that core's
      counter. A counter that already counts the same selection is
      shared (the boot ones too: AMD's 0 and 1, Intel's fixed counters,
      for both rings); else a free general counter is set from 0 (Intel:
      its bit in `IA32_PERF_GLOBAL_CTRL`); `NO_COUNTER` when all count
      something else. It returns rdpmc's number. Counters are never set
      back to 0 for a claim: whoever reads takes differences.
    - `perf::release(cpu, counter)` gives one claim of the caller's
      program back; the module also drops a program's claims when it
      ends (`programs::TOPIC`). A counter without claims keeps counting
      until the next claim sets it again.
    - Who holds what: a table per processor (`claims.cpp`), under one
      lock; processor numbers from `cpus::current()` (new, QKernel's
      module `cpus`).
    - On top: `perf_event_open` in `bin/linux` (`perf_events.cpp`): a
      Linux program counts itself on its own core; Linux's generic
      hardware events by Linux's tables, raw events, groups, the task
      clock. A counter belongs to a core, so the program's events count
      everything that core runs: on a shared core the other programs'
      work too.
    - Another program (built, 2026-12-22): `perf::claim_all`,
      `read_all` and `release_all` claim and read on every processor
      at once, each processor running its part through
      `cpus::run_on_all`, since where a program will run isn't known
      before it starts. `data/bin/perfstat PROGRAM ...` claims, reads
      everywhere, starts the program, waits for its end, reads again
      and prints the difference on the processors its threads ran on,
      added up and each: QKernel notes them in the program's `Usage`,
      where a core switching to one of its threads counts its CPU time,
      and keeps them with the ended program (`programs::processors`).
      The counts are those processors': on a shared one the other
      programs' and perfstat's own waiting too, on another core the
      thread's neighbours' there. A processor `run_on_all` missed at
      boot is marked as not set up, and is never claimed or read
      (without `CR4.PCE` a program's `rdpmc` would be a #GP).
    - Not yet: Linux's `perf stat COMMAND` (`perf_event_open` for a
      child, `inherit`), counters saved and restored per program on a
      shared core, sampling (the overflow interrupt).

## Testing

| Milestone | How |
|---|---|
| 1 | "CPU n" from every core, also from the AP that runs `data/test/typing` |
| 2 | the boot line with `-cpu host`; "perf: no counters" with QEMU's default model and under TCG; boot goes on either way |
| 3 | `data/test/perftest`: the empty loop costs a few instructions per iteration; instructions per system call are the same in every run (cycles vary) |
| 4 | a loop over a 64MB buffer has many last-level cache misses, one over 4KB almost none; built: `data/test/linux_perf` (`Src/user/linux/tests/perf.c`, through `bin/linux`) counts a loop's instructions and branches, a group, the task clock, running out, `enable_on_exec`; passes in QEMU (Intel) and on the E-350 (2 general counters free there: the test gives each part's events back, its group counts both rings and so shares the boot counters); `perfstat data/test/primes 1 2000000`: 751M instructions, 190M branches in QEMU (6 or 2 processors), 779M and 198M on the E-350 in 3.0 s at 0.16 instructions per cycle, its cache events "not counted" (2 counters free) |

## Risks and open questions

- **QEMU's model**: whether `-cpu host` gives the guest the PMU by default
  (QEMU's `pmu` property) is to be confirmed in milestone 2. KVM allows it
  on this machine (`/sys/module/kvm/parameters/enable_pmu` is `Y`).
- **A virtual PMU counts a little extra**: under KVM the counters also
  count some of the hypervisor's work for the guest; numbers are for
  comparing, not exact.
- **Cycles vs. reference cycles**: core cycles change with the clock
  speed (turbo, power saving), reference cycles don't. For "how long",
  use reference cycles or the TSC; for "how much work", instructions and
  core cycles.
- **`rdpmc` doesn't wait** for earlier instructions to finish. Precise
  measurements of a few instructions need `lfence` before and after it.
- **Hyper-Threading**: with it on, general counters 4-7 belong to the
  other thread of the core; CPUID reports 4.
