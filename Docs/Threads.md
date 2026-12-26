# Threads in programs

A program can run several threads. Each is a kernel thread (QKernel knows
every one), in the program's address space, in ring 3. A thread runs either
on a core of its own or as a task on a shared core, where it is switched
cooperatively with the other tasks (`Docs/Cooperative.md`). The program says
what the thread needs; the kernel picks the core. Threads wait for each other
on words in the program's memory (Linux's futex) or through `join`; their
stacks are mapped by the kernel with unmapped room below them. Thread-local
storage is native in gcc builds and emulated in clang builds. POSIX threads
are in libpthread, and picolibc is built thread-safe.

The code, followed step by step with diagrams: `ThreadsWalkthrough.md`.

## Placement

`threads::start` asks three questions about the new thread, and the kernel
turns the answers into a place (the program never names a processor). Zero
is always the least demanding answer:

- **How intensive its work is** (`Work`): `LIGHT` (mostly waits: a shared
  core is enough) or `HEAVY` (computes: wants a core of its own).
- **How often it refers to memory it shares with the thread that starts it**
  (`SharedMemory`): `RARELY` (another core, away from that thread's caches
  where there is a choice) or `OFTEN` (near it: an SMT sibling, else a core
  in the same L2 or L3 group).
- **What to do when that can't be met now** (`IfUnmet`): `START_ANYWAY`
  (start now, wherever there's room), `WAIT` (until it can be met) or
  `FAIL` (`threads::FAILED`).

What the kernel does with them (`Src/cpp/kernel/processors/threads/detail/placement.cpp`).
"The caller" is the thread that calls `start`; its core is the one nearness
is measured from:

| | `RARELY` | `OFTEN` |
|---|---|---|
| `LIGHT` | a task on the shared core with the fewest tasks | a task on the caller's own core, if that core is shared; else unmet |
| `HEAVY` | a free unshared core other than the caller's, farthest first: another L3, then another L2, then an SMT sibling | a free unshared core that shares something with the caller's, nearest first: an SMT sibling, the same L2, the same L3; none of those is unmet |

A `HEAVY` thread's core is claimed for it alone (`cpu::claim`). The boot
processor is never used. When the place can't be had:

- `START_ANYWAY`: a `HEAVY` thread takes any free core of its own
  (`cpu::claim_idle`), else the shared core with the fewest tasks; a `LIGHT`
  one takes the shared core with the fewest tasks, else any free core.
  Nothing free at all: `FAILED`.
- `WAIT`: the caller rests 1 ms and asks again, until the place is free or
  the program is asked to end (then `FAILED`). It can wait forever: when the
  caller waits for its `HEAVY` thread while it holds the only free core (the
  E-350 has one AP), the thread never starts.
- `FAIL`: `FAILED` at once.

Which core each thread of a program is on: `threads::info(program, index)` (QKernel's module `threads`, open to programs, only reads), which `ftasklist` shows.

libpthread's default is `LIGHT`, `RARELY`, `START_ANYWAY`: a task on the
shared core with the fewest tasks (`pthread_attr_setplacement_np` changes
it). A thread runs on a core of its own only when it asks for one: the
user's rule (2026-12-24), only short-lived work that waits until a core is
free (`HEAVY` with `WAIT`). Before, the default was `HEAVY`: a thread
whose program said nothing took a free core for as long as it lived, so
Node under `bin/linux` (which starts a Linux program's threads with the
default, `threads.cpp`) held every free core with threads that mostly wait.

### Compared with Linux

On Linux a thread runs wherever the scheduler puts it, time-sliced with
everything else, unless the program pins it; QOS has no time slices
(`Cooperative.md`), so where a thread goes is decided once, when it starts,
and the program describes the thread instead of naming processors. Roughly
what each answer does, in the terms of a Linux program:

| QOS | about the same as, on Linux |
|---|---|
| `HEAVY` | a thread pinned to a core no other thread uses: `pthread_setaffinity_np` with one CPU, on a core taken out of the scheduler's hands (`isolcpus`, a cpuset of its own); it runs until it waits, nothing else is ever switched in |
| `LIGHT` | a thread that mostly sleeps, sharing a core with others (`SCHED_OTHER` on a busy core, or `SCHED_IDLE`); here it shares one of the shared cores cooperatively: it runs until it waits or yields, then the next task |
| `RARELY` | choosing the CPU for the affinity mask so that the thread doesn't share caches with its creator (another L3, another L2, as `lscpu -e` or `hwloc` show them) |
| `OFTEN` | choosing it next to the creator: its hyper-thread sibling (`thread_siblings_list`), else a core on the same L2 or L3 |
| `START_ANYWAY` | `pthread_create` as usual: the thread starts, wherever there's room |
| `WAIT` | no counterpart; as if `pthread_create` blocked until a core of the kind asked for were free |
| `FAIL` | `pthread_create` failing (`EAGAIN`) instead of starting the thread somewhere worse |

What has no counterpart: QOS never takes a core away from a thread to run
another (`sched_yield` and waiting are the only switches), there are no
priorities between threads (`SCHED_FIFO`, `SCHED_RR` and `sched_priority`
change nothing), a program never names a processor (no affinity masks:
`pthread_setaffinity_np` doesn't exist), and a thread never moves to
another core once it runs. In libpthread, `pthread_getschedparam` says
`SCHED_OTHER` with priority 0 and `pthread_setschedparam` accepts only
that (anything else `EPERM`); `pthread_attr_setschedpolicy`,
`pthread_attr_setscope` and `pthread_setaffinity_np` aren't there.

## What processors share

Nearness comes from the processor's topology. Processors the MADT lists are
not all alike:

| Kind | What it is | What the processors share | Where |
|---|---|---|---|
| **SMT** (Intel Hyper-Threading, AMD SMT since Zen) | two (some Xeon Phi: four) logical processors on one core | execution units, L1 and L2 caches, TLBs, branch predictors; each gets roughly 50-70% of a core when both are busy | most Intel cores since Nehalem, AMD Zen |
| **Cluster multithreading** (AMD Bulldozer to Excavator) | a "module" of two integer cores | the FPU/SIMD unit, the front end, L2 | AMD FX, A-series APUs of 2011-2017 |
| **Cores sharing an L3** (AMD CCX/CCD, Intel tiles) | groups of cores on one cache | the L3; between groups, a cache line crosses the interconnect (2-3 times the latency) | Zen, server parts |
| **Hybrid cores** (Intel P- and E-cores) | fast and slow cores in one package | the L3 (E-cores also share an L2 in clusters of 4) | Intel since Alder Lake |
| **NUMA nodes** | sockets or dies with their own memory | nothing close: memory on another node is slower | multi-socket and some single-socket servers |

Each core reads its own CPUID as it starts into `cpu::Cpu::place`
(`qos/kernel/topology.h`, `Src/cpp/kernel/processors/topology.cpp`): its APIC
ID and the shifts that split it into package, core and SMT thread, which
processors share its L2 and its L3, and on hybrid processors the core type.
How each CPUID leaf is read: `Kernel.md`, "Topology". Placement uses three
comparisons: the same `core_id()` (SMT siblings), the same `l2_id()`, the
same `l3_id()`. The NUMA node is not read. Modules and programs read the
topology through `cpus::topology` (`bin/lscpu`).

The E-350 (Bobcat) has two cores, no SMT, no shared FPU and an L2 per core:
none of this applies to it. Under KVM with `-cpu host`, QEMU shows SMT when
it is given a topology (`SMP_TOPOLOGY=sockets=1,cores=4,threads=2`,
`run.sh`); QEMU can't emulate hybrid cores. With threads in QEMU the MADT
lists the BSP's sibling first, so `startup`'s shared AP 1 shares the BSP's
core.

## The module `threads`

QKernel's own module (`qos/modules/threads.h`, `Src/cpp/kernel/modules/threads_module.cpp`,
the work in `Src/cpp/kernel/processors/threads/`, kernel side
`qos/kernel/threads.h`, import library `Output/libthreads.so`). Every
program imports it (`libthreads.so` is in the C library's link group).

- `start(entry, argument, stack_top, thread_pointer, work, shared_memory, if_unmet)`:
  the new thread's id or `FAILED`. `argument` is a `void *` handed on to the
  thread; `nullptr` is refused. `stack_top` is any 16-byte aligned top in the
  program's writable memory. `thread_pointer` is the thread's TLS base from
  its first instruction (0: none). Programs call it through the runtime,
  `qos::runtime::threads::start` (`qos/runtime/threads.h`: the entry a
  function, the placement the module's enums, the TLS block, the id or
  nothing).
- `exit(value)`: ends the calling thread (from the main thread: the program).
- `join(thread, exit_value)`, `try_join` (`join` without waiting).
- `self()`: the calling thread's id; `MAIN` (0) in the program's first
  thread. Ids count up from 1 and are never reused.
- `allocate_stack(size)`, `release_stack(top)`: below, "Stacks".
- `wait_while(address, expected, timeout)`, `wake_waiting(address, count)`:
  below, "Waiting".
- For modules only (`MODULES_ONLY`): `prepare_wake`, `wait_for_wake`,
  `cancel_wake`, `wake(program, thread)`: below, "Waiting".

`start` runs on the caller's core and hands the placement to the boot
processor (`forwarded_calls::call`, as a forwarded system call), which
checks the request, takes a slot, places the thread and adds it as a task or
runs it on its core. `allocate_stack` and `release_stack` are carried out on
the boot processor too: the program's page tables change only there.

## A thread in QKernel

A thread is a slot in a table that grows (`qos/kernel/growing_table.h`): id,
program, entry, argument, stack top, TLS base, core, state (`FREE`,
`STARTING`, `RUNNING`, `ENDED`), exit value and the `join` waiting for it.
Its stacks, registers and x87/SSE state are those of its task or its core,
so nothing is kept twice. QKernel keeps the running thread per core
(`cpu::Cpu::running_thread`), swapped by `tasks` with the program. An ended
thread keeps its slot until `join` collects it or the program ends.

Its first frame, written by the boot processor below `stack_top`: 32-bit,
the return address is `threads::exit`'s trampoline, then the argument, then
0 (20 bytes); 64-bit, the return address is a stub that calls `exit` with 0,
then the argument (also in `RDI`), then 0 (24 bytes). A thread function that
returns ends the thread with 0.

A shared core's tasks are a table that grows: threads are tasks there like
programs.

## Stacks

`allocate_stack(size)` gives a stack in a 4MB slot of its own of the
program's thread stack area, `0xC0000000`..`0xD0000000` (64 slots,
`threads::MAX_STACKS`; the heap area ends at `0xC0000000`). The stack is at
the top of its slot, at most `threads::MAX_STACK` (4MB less a page); the rest
of the slot is never mapped, so an overflow faults and ends the thread with
139. The slot is taken at random. `release_stack` only frees the slot: its
pages stay for the next stack there and go with the address space. Nothing is
unmapped while the program runs, so no TLB shootdown is needed although its
threads run on several cores. Details: `Kernel.md`, "Thread stacks".

## Waiting

- **`join` and `end_all`** wait through `tasks::Waiter` (`prepare`, `wait`,
  `wake`), without looking every so often. A task on a shared core becomes
  `BLOCKED` and gives the core to the others (the scheduler halts only when
  none of its tasks can run); a flow alone on its core halts. `wake` makes
  the task `READY` and sends its core an IPI on `WAKE_VECTOR`. The waiting
  side registers under the lock of what it waits for and checks there, so a
  wake between the check and the wait isn't lost.
- **Waiting on a word** (`wait_while`, `wake_waiting`; Linux's futex): the
  32-bit word at `address` (4-byte aligned, the program's memory) is compared
  with `expected` under the lock `wake_waiting` takes; if it still holds it,
  the flow waits on a `tasks::Waiter` until a `wake_waiting` on that address,
  or the timeout (in microseconds, 0: none; `tasks::wait_for` rests for the
  time left, at most 0.1 s at a time, and a wake ends the rest). The waiters
  are a table that grows, keyed by program and address. Results: `WOKEN`,
  `CHANGED`, `TIMED_OUT`, `FAILED`. The program's end wakes them all.
- **Waits a module ends**: a module that makes the calling flow wait for
  something it notices itself (`netstack`'s sockets, `fs`' locks and local
  sockets) calls `prepare_wake`, records the program's number and `self()`,
  looks once more, then `wait_for_wake(timeout)` (or `cancel_wake`); the
  noticing side, on any core, calls `wake(program, thread)`. A wake after
  `prepare_wake` counts, also one before `wait_for_wake`.
- **Still polling**: `start`'s `WAIT` (for a free core), `EVENT_WAIT`,
  forwarded system calls.

## Ending

- `EXIT_THREAD`, `threads::exit` and a returning thread function end the
  calling thread only.
- `EXIT` ends the program from any thread (the user's choice, 2026-12-26), and
  so do `exit()` and `_exit()`. From a side thread (`programs::end_from_thread`)
  it asks the program to end as `END` does, below, and the main thread ends
  with the code given (`Program::ending_code`; the first to ask decides). Before,
  it ended only the calling thread: a Linux program whose `exit_group` came
  from a side thread (Go's often does) never ended, that thread gone with
  `bin/linux`'s lock.
- A CPU exception ends only its thread (exit value 128 + the signal).
- When the main thread ends (or `END`, or `EXIT` in a side thread), `threads::end_all` sets `is_ending`
  (no thread starts after that; one not begun yet never runs and ends with
  128 + 9), wakes the `join`s and `wait_while`s waiting, sends each running
  thread's core an IPI on `apic::END_VECTOR` (in ring 3 the thread ends at
  once; in a system call or module call it ends on its way out), waits until
  every other thread has ended, frees their slots, and only then does the
  program end and its memory go. `END` sends the same IPI to the program's
  own core, so a program spinning in ring 3 ends too.

## Memory and copies while threads run

- `PROTECT_PAGES` and `UNMAP_PAGES` are refused for a program with threads:
  another core's TLB would keep the old pages.
- A copy of the program (`COPY_PROGRAM`, `fork`) has only the calling
  thread, as POSIX's `fork`: the others' memory is copied as it was. Of the
  thread stack slots it keeps only the caller's, if its stack is in one.

## Limits

QKernel's tables of threads, waiters and tasks have no fixed size. A
program's threads are limited by its `RLIMIT_NTHR` (`qos/abi/limits.h`
`THREADS`, NetBSD's name: the threads it runs at once, its first included;
unlimited by default). `threads::start` refuses one more and
`pthread_create` gives `EAGAIN` (`data/test/rlimtest`). Fixed: 64 thread
stack slots per program; the kernel's stack area (`qos/kernel/stacks.h`)
and its list of freed stack slots (`FREED_SLOTS`, 64).

## POSIX threads

**libpthread** is a library of its own (`Src/user/compat/pthread/pthread.cpp`,
`Output/libpthread.a`). Only programs that start threads link it: with
`-lpthread`, `-pthread` (the specs turn it into `-lpthread`) or CMake's
`find_package(Threads)` and `Threads::Threads` (the toolchain file tells
FindThreads where `pthread_create` is, since its link checks can't link).
Ports that call pthread functions need it too (`sshd`: libssh's mutexes).
What the C library needs in every program stays in libposix
(`Src/user/compat/posix/threads/`): each thread's record and which one runs
(`thread_records.cpp`), waiting and the lock on a word (`waiting.cpp`),
picolibc's locks and `errno` (`libc_locks.cpp`).

- `pthread_create` takes the stack from the kernel (`allocate_stack`,
  256KB by default; given back with `release_stack` when the thread is
  joined or reaped), callocs a record, puts the thread's block of
  thread-local storage at the top of its stack, adds the record to
  libpthread's table (`thread_table.cpp`, it grows with `realloc`: for join
  and the reaper) and calls `threads::start` with the attributes' placement.
  The thread starts with its TLS base set; its first act is to point its
  thread-local record pointer at its record. Which thread runs is that
  pointer (none: the main thread), so `pthread_self` and `errno` cost one
  load, no kernel call.
- Mutexes (normal, recursive, error-checking, `pthread_mutex_timedlock`),
  conditions (a sequence word), read-write locks, once, keys, barriers and
  semaphores are words changed atomically, waited on with `wait_while` only
  when contended.
- Detached threads are reaped (`try_join`) at the next `pthread_create`,
  `pthread_join` or `pthread_detach`. `pthread_exit` in the main thread
  waits for the others, then `exit(0)`.
- `pthread_atfork` handlers run around `fork`; the copy keeps only the
  calling thread's record.
- `pthread_sigmask` is `sigprocmask`: signals are per program.
- Not there: `pthread_cancel`, `pthread_kill`.

## The C library

picolibc is built `-Dsingle-thread=false -Dstdio-locking=true
-Derrno-function=__qos_errno`. Its locks (one recursive lock for malloc,
atexit and the environment; one per `FILE`, made on first use from a pool of
32, then malloc) are libposix's, on words. `errno` is `*__qos_errno()`,
which returns the address of libposix's `thread_local int`
(`libc_locks.cpp`), as glibc's `__errno_location` does: each thread's is in
its block of thread-local storage. There is no global `errno` symbol: a
library built before `errno` became per thread no longer links (`./ports.sh
NAME` rebuilds it; `nm LIB | grep ' U errno$'` finds one).

## Native TLS

`thread_local`, `__thread` and libposix's record pointer work in gcc builds,
without a loader (programs are static):

- `user.ld` gathers `.tdata` and `.tbss` (`PT_TLS`, which QKernel ignores).
- The runtime (`Src/user/runtime/thread_storage.cpp`,
  `qos/runtime/thread_storage.h`) makes a thread's block from them (variant
  II: the variables just below the thread pointer, which points at itself)
  and makes it the thread's base with `SET_THREAD_BASE`: in 32-bit programs
  the base of `GS` (the call sets it in the processor's GDT entry
  `gdt::THREAD_DATA` and returns the selector to load), in 64-bit programs
  `FS`'s base. In 64-bit programs its second argument chooses `GS`'s base
  instead (`usermode::Base::LAYER`): `bin/linux` finds its own stack of each
  thread through it.
- `crt0` makes the main thread's block, on its own frame; `pthread_create`
  makes a new thread's at the top of its stack and gives its thread pointer
  to `threads::start`, which starts the thread with the base set already: no
  system call in the thread, and no moment in which it runs without. A
  thread started without one (`thread_pointer` 0) faults on its first
  thread-local variable (`errno`, the C library's locks) unless it makes and
  uses one itself.
- QKernel and the modules never use the register, so it stays as it is
  through calls and interrupts; a switch between tasks on a shared core keeps
  it with its base (both bases in 64-bit; `tasks::run_task`/`switch_out`, `usermode::thread_data`).
  A program or thread starts with base 0 unless given one. A copy of the
  program (`fork`) starts with its original's base.
- Shared libraries can't have TLS (the linker refuses `PT_TLS`). `bin/linux`
  shares the base with its Linux program (`Docs/LinuxPrograms.md`).
- The only thread-local variable in every program is libposix's record
  pointer.

## Emulated TLS

clang builds use emulated TLS (`Src/user/runtime/emutls.cpp`): a variable
gets an index on first use; each thread an array of its copies under one
pthread key (libpthread's functions referred to weakly: without it, one
array for the one thread), freed at the thread's end after its
`thread_local` destructors (`__cxa_thread_atexit`; the main thread's run at
exit).

## CPU time

Counted per core (`program.cpp`), so a program running on several cores at
once adds each core's share; `programs::processors` says which processors
its threads ran on.

## Tests

- `data/test/threadtest`: the module directly: counting on three cores with
  atomics, exit values, joining twice, joining itself or `MAIN`, a thread on
  a shared core joining one beside it there, `self` on both kinds of core,
  x87 kept across switches, a fault, stacks (an overflow faulting, slots
  reused, `MAX_STACKS` and no more), refused stacks and arguments, and at its
  end a thread yielding and one spinning in ring 3 that the program's end
  must end. Run with 6 processors, with `SMP=8
  SMP_TOPOLOGY=sockets=1,cores=4,threads=2`, and twice in a row from `sh`.
- `data/test/pthreadtest`: POSIX calls only: a counter under a mutex,
  join results, a queue on a condition, once, keys and their destructors, a
  barrier, `errno`, malloc and printf in several threads at once,
  semaphores, read-write locks, a timed wait, recursive and error-checking
  mutexes, detached threads reaped, the main thread not joinable, `_exit` in a
  thread while the main thread joins, sleeps or spins.
- `data/test/tlstest`: a large TLS block (initialised and zeroed variables,
  alignment, variables from several files, a copy per thread, objects made
  and destroyed per thread, a `threads::start` thread given a block,
  `fork`). `data/test/gstest`: a thread given a base starts on it, on a
  shared core and on one of its own, and the next one there starts without.
- `data/test/manythreads` (the tables grow), `data/test/rlimtest`
  (`RLIMIT_NTHR`).

## Not built yet

- libstdc++'s `std::thread`, `std::mutex` on pthreads (`gthr-posix.h`;
  programs use `gthr-single.h`).
- Guarded static locals (programs are built `-fno-threadsafe-statics`).
- Locks in the runtime's own streams (`qos::runtime::stream`).

## Current limitations

- **Nearness is measured from the thread that calls `start`.** A thread
  can't be placed near or away from another thread of the program ("next
  to worker 3", from the main thread); the way now is to have that thread
  start it. A reference thread for `start` (an id, 0 for the caller, and in
  libpthread an attribute next to `pthread_attr_setplacement_np`) would
  change the export, so libpthread and every caller of `start` would be
  rebuilt; whether it is wanted is open.
