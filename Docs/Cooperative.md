# Cooperative multitasking on chosen cores: plan

Before this plan every program had a core of its own (an AP; the boot
processor runs no programs): `programs::run` claimed an idle AP and the
program ran there until it exited. On a machine with few cores that wasted
them: the AMD E-350 has one AP, so one program at a time (`sbin/probed` held
it).

The plan: let chosen cores be **shared**. A shared core runs several
programs, switching between them only where a program gives the core
away (cooperative: no timer preempts a program). Everything else stays as
it is.

Status: all four milestones done (2026-12-08). Open: a check that no lock is held at a yield (see milestone 3).

## Decisions (made)

1. **The boot policy decides which cores are shared**: the module `startup`,
   before it starts programs. By default **AP 1 is shared** on every machine
   that has one (until 2026-12-09 only with exactly one AP); the constant
   `SHARED_AP` in `startup` says which. More can be shared
   later ("How many shared cores", below).
2. **Programs opt in when they are started**: a run option, the sharing
   mode (`programs::Sharing`, the field `programs::Redirect::sharing`):
   `OWN_CORE` (the default: only a core that isn't shared, as today),
   `ALLOWED` (a shared core first, else a core of its own) or `ONLY`
   ("shared exclusively": only a shared core; without one it doesn't
   run). A shared core takes only programs started with `ALLOWED` or
   `ONLY`; the others get a core of their own (or wait, or fail, as
   `IfNoFreeCore` says), as today.
3. **A core that isn't shared stays exactly as today**: one program, no
   task switching in its path. 
4. The boot processor never runs programs, shared or not.

## How many shared cores

The user's choices (2026-12-30):

- **One at boot**, AP 1, on every machine. A second one at boot (with more
  than 4 processors) was tried and taken back: the programs started at boot
  spread over both and never end, so it could never be given back.
- **More at any time:** `sudo cores --share N` (`sbin/cores`,
  `cpus::share`, clearance 3 or lower), for a core no program has to itself.
  A program or thread goes to the shared core with the fewest tasks and
  stays there.
- **Given back when asked, once empty:** `sudo cores --unshare N`
  (`cpus::unshare`). The core takes no new programs or threads and is an
  ordinary one again as soon as the last there has ended; nothing is moved
  or stopped. `--share` before that keeps it. Not chosen: a core that stops
  being shared by itself whenever it is empty (gone after the first short
  command), or after a time.
- **One always stays shared:** `sh`'s programs run only on a shared core.

`share` and `unshare` run on the boot processor, where every task is added,
so none can be on its way to a core that is given back. The core itself
leaves the scheduler (`tasks::serve_shared`, `leaves()`), under its
`wait_lock`, and takes its own kernel stack again.

Measured (QEMU, 6 processors): Node runs a loop of 10^8 integers in 59-178
ms with two shared cores (one run of six 419), 505-526 ms with one: V8's
compiling thread no longer waits for the script to rest, unless it happens
to be put on the script's core. A program that never rests blocks only
its own core; new ones still go there too, as busy isn't looked at, only the
number of tasks.

## Interrupting oneself

Built 2026-12-30 (the user's choice): a program can ask to be interrupted at
a time (the system call `INTERRUPT_AT`, `qos/kernel/program_alarm.h`): the
thread then goes on in an entry of its own, wherever it was in ring 3. This
is no preemption: the core goes to nobody else by it, and only a program
that asked is interrupted. `bin/linux` uses it for `alarm` and the other
timers (`LinuxPrograms.md`, "Timers").

- One time per thread; on a shared core each task keeps its own. If another
  program has the core at that time, the interrupt comes when the thread has
  it back; if the thread is in a system call or module call, at its end.
- The core's own APIC timer brings it, the one `apic::nap` rests with. A rest
  stops it, so every return to ring 3 starts it again if needed
  (`program_alarm::go_on`).
- Not built: one thread interrupting another (`OpenWork.md`).

## What QOS assumed, and what changed

| Before | Needed for a shared core |
|---|---|
| One kernel stack per core for ring 3 (`usermode::prepare`, the TSS's `esp0`) | one per program on a shared core: a program can be suspended in the middle of a system call or module call (waiting in `EVENT_WAIT`, in netstack) |
| `usermode::run()` is one call per core that returns at `EXIT`; the kernel's state is saved on the core's stack | a task per program with its own saved state; `EXIT` switches to the next task instead of returning |
| No FPU/SSE state is saved (one program per core) | `fxsave`/`fxrstor` on every switch, 512 bytes per task (programs use floats) |
| The program running here is `running[cpu]` (`program::current`) | the same, updated by the switch |
| Thread-local storage: none | nothing to switch (since native TLS: the thread's base, `GS`'s or `FS`'s, `Threads.md`) |
| Waits spin or nap: `EVENT_WAIT` polls, `nanosleep` spins in ring 3, netstack rests (`uptime::nap`), terminal input polls | each is a **yield point** on a shared core |

## The pieces

- **Task**: per program on a shared core: kernel stack, saved callee-saved
  registers and ESP, FPU area, address space (CR3), the program.
- **Run queue**: one per shared core, round robin.
- **`yield`** (QKernel, `qos::tasks::yield()` or similar): if this core
  is shared and another task is ready, save this one (registers, ESP,
  FPU), switch kernel stack, CR3, `TSS.esp0`, `running[cpu]`, restore
  the next one and continue it. On a core that isn't shared: nothing
  (the caller then naps or pauses as now).
- **Yield points**: a system call `YIELD` (libposix's `sched_yield`);
  `EVENT_WAIT`; `nanosleep` (through `YIELD`); netstack's
  `polling::rest()` (yield on a shared core, else `uptime::nap`, exported
  to modules); reading a terminal (`channels`). A program that computes
  without waiting keeps its core until it waits: that is cooperative
  multitasking, and why programs must opt in.
- **No yield while holding a lock**: every yield point above lies outside
  locks; `yield` checks it (a count of held spin locks per core, or
  interrupts being on) and halts with a message if not, so a violation
  shows at once.
- **Idle**: when every task on the core only yields (all wait), halt
  briefly (`apic::nap`) between rounds instead of cycling at full speed:
  the E-350's temperature (`Docs/references/e350/qos/FINDINGS.md`).
- **Placement**: `programs::run` with `ALLOWED` puts the program on a
  shared core (the one with the fewest tasks); with none, on a free core
  of its own. With `ONLY`: a shared core, else not at all. With
  `OWN_CORE`: a free core that isn't shared, as today.
- **`run_on_all`** (QKernel, `cpu.cpp`) reaches a shared core through its
  IPI as before; the function runs on whichever task is current there.
- **Per-program counters** (`Perf.md`, milestone 5) need saving at each
  switch too; not part of this plan.

## Milestones

Each ends in something visible and leaves the system working.

1. **Sharing as a setting, nothing shared yet**: `startup` decides (one AP:
   shared, unless turned off) and tells QKernel (`programs::share_core(cpu)`
   or `cpus::share(cpu)`); `programs::run` gets the sharing mode; a boot line
   "CPU 1: shared" / "no core shared". Programs still run one per core.
   *Done:* `cpus::share(cpu)` (QKernel's module `cpus`, `cpu::share`) marks an
   AP shared and prints "CPU 0x01: shared" (nothing is printed when none is);
   `startup` shares AP 1 on every machine that has one (`SHARED_AP`; until
   2026-12-09 only the one AP of a two-core machine: then `bin/sh`, whose
   programs run only on a shared core, couldn't start any with more cores) and
   starts the shell, `ftasklist` and the daemons
   (`Src/modules/startup/startup_module.cpp`) with `Sharing::ALLOWED` (the field `programs::Redirect::sharing`; bits 9-10 of
   `run`'s `streams` word, `SHARING_SHIFT`). `programs::start` takes the
   shared core with the fewest tasks first (`ALLOWED`, `ONLY`), then
   `cpu::claim_idle(sharing)` an unshared one (`OWN_CORE`, `ALLOWED`;
   none for `ONLY`);
   `claim_idle_waiting` returns at once when no core could ever take the
   program ("no unshared processor", "no shared processor (it runs only on
   one)"), where it used to wait for good. Tested: with CPU 1 shared among 6,
   a program with `ONLY` ran on CPU 1, `ALLOWED` ones went there when it was
   free and elsewhere when not, `OWN_CORE` ones never; with nothing shared,
   `ONLY` didn't run; with sharing turned off on 2 processors, the old
   behaviour. With `SMP=2`: CPU 1 shared, `probed` on it, `motd`, `ls`,
   `typing` and `lspci` not run; with 6 processors nothing changed then.
   Modules and programs ask which processors are shared with
   `cpus::is_shared(cpu)` (open to programs, as `cpus::count()`); only
   `startup` changes it (`cpus::share`, modules only).
2. **Tasks and the switch** (QKernel): a kernel stack and FPU area per
   task, `yield`, the run queue; `usermode::run`/`EXIT` per task. Test: two
   programs that print and call `YIELD` in turns on one shared core
   (`SMP=2`).
   *Done:* `qos::tasks` (`Src/cpp/kernel/processors/tasks.cpp`, `qos/kernel/tasks.h`).
   `cpu::share` hands the AP `tasks::serve_shared`, its scheduler, for
   good (the core is never claimed again); `programs::run` puts a program
   with `ALLOWED` or `ONLY` on the shared core with the fewest tasks
   (`tasks::add`: no fixed number per core since 2026-12-20, 32 before; `ALLOWED` falls back to
   a core of its own, `ONLY` fails: "its shared processors are full", "no
   shared processor"). Each task has a base stack (2 pages: its program's
   `enter_user` frame) and a kernel stack (4 pages: `TSS.esp0`), both
   allocated and freed on the BSP (`tasks::free_ended`, called by
   `programs::run`). The switch (`switch_stack`: EFLAGS and the
   callee-saved registers on the stack, ESP saved) goes through the
   scheduler, round robin; per task it saves and restores CR3,
   `usermode::swap_return` (where `EXIT` returns), `program::swap_running`
   (`program::current`), the running thread and its base
   (`threads::swap_running`, `usermode::thread_data`), `TSS.esp0` and the x87,
   SSE and AVX registers (`qos::fpu`, `qos/kernel/fpu.h`, `Avx.md`; a program or
   thread starts with clean ones, `usermode::run`). A task
   whose program ended is marked ended by the scheduler, once it has left
   the task's stack. The system call `YIELD` (`syscall::FIRST` + 13) gives the core to the
   next ready task, and returns at once on a core that isn't shared or
   with nothing else to run. Tested with `data/test/yieldtest NAME COUNT`
   (a value kept in `st(0)` across each `YIELD`): two of them, 50 turns
   each, on CPU 1 of `SMP=2` alternated turn by turn (about 95 switches),
   both with every value back. With `SMP=2` and the normal startup,
   `probed`, both Luas and `nettermd` are tasks on CPU 1 (`probed`
   answers; the others wait for their turn until netstack's waits yield,
   milestone 3).
3. **Yield points**: `EVENT_WAIT`, `nanosleep`, netstack's rest, terminal
   input; the idle nap. Test: on `SMP=2`, `probed`, Lua and `nettermd`
   on CPU 1 at once, each answering.
   *Done:* `tasks::rest(microseconds)` (QKernel): on a shared core with
   other ready tasks, give the core away marked as resting; else
   `apic::nap`. The scheduler naps the core when every task has come back
   resting since one did work (`rests_in_a_row`), for the last time asked.
   It is behind every wait: `uptime::nap` (so netstack's
   `polling::rest()`, unchanged), `channels`' terminal input (200 µs),
   `EVENT_WAIT` (200 µs, for programs on any core now: it rested with
   `pause` before; since 2026-12-30 these two sleep until an event wakes
   them, `Docs/Kernel.md`, Events), the system call `YIELD` with a time in EBX (0: a plain
   yield), which libposix's `nanosleep` uses between clock reads (at most
   1 ms) and `sched_yield` with 0. No lock is held at any of them (checked
   by reading; there is no check in `yield` yet). Tested with `SMP=2` and
   the normal startup: `probed`, both Luas and `nettermd` on CPU 1 at
   once: `probed` answered, the Lua behind `nettermd` answered over telnet
   (`print('telnet lua: ' .. 6*7)`), and the Lua on the screen took typed
   keys (`6*7`, 42).
4. **The E-350**: its startup with CPU 1 shared: `probed`, Lua on the
   screen and `nettermd`; temperature checked through `probed` (it should
   stay near 72 C when all wait).

   *Done:* flashed through `probed` (`tools/probe.py --flash`); the E-350
   boots with "CPU 0x01: shared", and `probed`, both Luas and `nettermd`
   run there together: `probed` answers, the Lua behind `nettermd`
   answered over telnet (`E-350 telnet lua: 42`). With all of them
   waiting, CPU 1 is in C0 12% of the time (MPERF/TSC 0.121; 3.5% with
   `probed` alone, 100% before the naps) and the temperature stayed at
   71-71.5 C for five minutes (87.5 C before the naps, 73 C under Linux).
   `Docs/references/e350/qos/` has the numbers.

   *Since 2026-12-16 a rest is as long as asked:* a task that rests has a
   time before which it gets no turn (`rests_until`), and when all rest the
   core naps until the first is due; an IPI that ends the nap early lets all
   look again. Before, a resting task still got a turn every round while
   any other worked, and the core napped for what the last one had asked
   (`rests_in_a_row`): a `sh` resting 10 ms held a download up that waited
   200 µs. A rest is at most 0.1 s. The waits became longer with it: for keys
   10 ms, for the network 200 µs while something comes, 1 ms after 20 ms
   and 5 ms after a second of quiet (`netstack/polling.cpp`; since the cards
   have interrupts a waiting flow is woken when something came, and looks
   itself after such a rest only while a card has none; libposix's
   `poll` the same), `nanosleep` as long as it is asked for. On the E-350,
   `probed`, `ftasklist`, `sh`, `lua`, `nettermd` and `sshd` waiting went from
   2.8% to 1.3% of the core together.

## Testing

| Milestone | How |
|---|---|
| 1 | boot lines with `SMP=2` (shared) and the default 6 (CPU 1 in both); with sharing turned off, `SMP=2` boots as today |
| 2 | two test programs alternate their lines; their floating point results stay right (FPU saved); one exits, the other goes on |
| 3 | `SMP=2`: `tools/probe.py` against `probed` while Lua takes keys and `nettermd` answers telnet |
| 4 | the E-350 through `probed`: the programs listed, CPU 1's time in C0 (MPERF/TSC) low when all wait |

## Risks and open questions

- **A program that doesn't yield** starves its core's others. Opt-in
  limits it to programs that are written for it; a watchdog (a message
  when one runs longer than, say, a second without yielding) could help
  find them.
- **Waits inside modules** that don't go through a yield point (an `ata`
  command waiting for the disk) still hold the core; they are short.
- **`run_on_all` timing**: a task suspended in a yield point holds no
  locks, so the IPI finds the core with interrupts on: fine.
- **Where the setting lives**: a constant in `startup` first; a file
  (`etc/cores.conf`) later if wanted.
