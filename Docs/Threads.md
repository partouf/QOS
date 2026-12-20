# Threads in programs: design options

Status: built (below, "Built"): kernel threads (choice 1B) that run
across cores (2C: placed per thread), switched cooperatively on shared
cores (3A), waiting on words in the kernel (4A), with stacks the kernel
maps with an unmapped page below (5B, kept for reuse: no shootdown), native TLS
through `GS` with `errno` a thread-local variable behind a function (6B) and emulated TLS
for clang builds (6A); POSIX threads in libposix, picolibc
thread-safe. Not yet: libstdc++'s `std::thread` (`gthr-posix.h`), guarded
static locals (`-fthreadsafe-statics`), locks in the runtime's own streams
(`qos::runtime::stream`), native TLS for gcc builds. The rest of this
document lists the choices with what each one costs.

## Decided: placement

`threads::start` asks three questions about the new thread, and the kernel
turns the answers into a place (the program never names a processor). Zero
is always the least demanding answer:

- **How intensive its work is** (`Work`): `LIGHT` (mostly waits: a shared
  core is enough) or `HEAVY` (computes: wants a core of its own).
- **How often it refers to memory it shares with the main thread**
  (`SharedMemory`): `RARELY` (another core, ideally away from the main
  thread's caches) or `OFTEN` (near it: an SMT sibling, else a core in the
  same L2/L3 group, from `cpus::topology`).
- **What to do when that can't be met now** (`IfUnmet`): `START_ANYWAY`
  (start now, wherever there's room), `WAIT` (until it can be met) or
  `FAIL` (`threads::FAILED`).

| | `RARELY` | `OFTEN` |
|---|---|---|
| `LIGHT` | a task on a shared core | a task on the main thread's own core (no other core touches its data) |
| `HEAVY` | a free core away from the main thread's caches | a free core: the main thread's sibling, else one in the same cache group |

`WAIT` can wait forever: when the main thread waits for its `HEAVY`
thread while it holds the only free core (the E-350 has one AP), the thread
never starts.

## Built

Through the code, with diagrams: `ThreadsWalkthrough.md`.

- **The module** (`qos/modules/threads.h`): `start`, `exit`, `join`,
  `self` (the calling thread's id, `MAIN` in the first thread: QKernel
  keeps the running thread per core, swapped by `tasks` with the
  program), `allocate_stack` and `release_stack` (choice 5B: a stack in
  a 4MB slot of its own of the program's thread stack area,
  `0xC0000000`..`0xD0000000`, with the rest of the slot below it never
  mapped, so an overflow faults and ends the thread with 139; a released
  slot keeps its pages for the next stack, so nothing is unmapped while
  the program runs and no TLB shootdown is needed; `Kernel.md`, "Thread
  stacks"). `start` still takes any stack top the program gives it; its
  argument is a `void *`, handed on to the thread, and `nullptr` is
  refused.
  `start` is a module call on the caller's core that hands the placement
  to the boot processor (`forwarded_calls::call`, as a forwarded system
  call: allocating stacks and adding tasks stay on the BSP); with `WAIT`
  the caller rests and asks again until it is met (or the program is
  asked to end).
- **Placement**: `LIGHT` → a task on the least busy shared core
  (`RARELY`), or on the caller's core if that is shared (`OFTEN`);
  `HEAVY` → a free unshared core (`cpu::claim`), farthest from the
  caller first (`RARELY`: another L3, another L2, a sibling) or nearest
  first (`OFTEN`: a sibling, the same L2, the same L3; nothing else
  counts as met). `START_ANYWAY` then takes any core with room.
- **The thread** (`qos/kernel/threads.h`): a slot in a table that grows
  (`qos/kernel/growing_table.h`, since 2026-12-20; 64 before) (id,
  program, entry, argument, stack, core, state, exit value); its stacks,
  registers and x87 state are those of its task or its core, so nothing
  is kept twice. Its first frame (written by the BSP below `stack_top`):
  the return address is `threads::exit`'s trampoline, then the argument,
  then 0, so returning ends it with 0.
- **Ending** (choice 7): `EXIT` and `threads::exit` end the calling
  thread only; a fault ends only its thread (exit value 128 + signal).
  When the main thread ends (or `END`), `threads::end_all` sets
  `is_ending` (no thread starts after that, one not begun yet never
  does), wakes the `join`s waiting, sends each running thread's core an
  IPI on `apic::END_VECTOR` (`irq_handler` gets the interrupted CS: in
  ring 3 the thread ends at once, `usermode::end_if_asked`; in a call, it
  ends on its way out, since system calls and module calls check again
  before returning), waits until every other thread has ended, frees
  their slots, and only then does the program end and its memory go.
  `END` sends the same IPI to the program's core, so a program spinning
  in ring 3 ends too.
- **Waiting** (`tasks::Waiter`, `prepare`/`wait`/`wake`): `join` and
  `end_all` wait without looking every so often. A task on a shared core
  becomes `BLOCKED` and gives the core to the others (it never halts for
  itself: the scheduler halts only when none of its tasks can run); a
  flow alone on its core halts; `wake` makes the task `READY` and sends
  its core an IPI on `WAKE_VECTOR`. The waiting side registers under the
  lock of what it waits for and checks there, so a wake between the
  check and the wait isn't lost. Still polling: `start`'s `WAIT` (for a
  free core), `EVENT_WAIT`, forwarded system calls.
- **Waiting on a word** (choice 4A; `threads::wait_while(address,
  expected, timeout)` and `wake_waiting(address, count)`, Linux's futex):
  a table of waiters keyed by program and address (it grows: every thread
  and each program's main thread at once), the word compared under the same
  lock `wake_waiting` takes, the wait a `tasks::Waiter` (`wait_for` with a
  timeout: rests in steps of at most 1 ms). `ask_to_end` (`END`, or the
  main thread's end) wakes them. `try_join` is `join` without waiting.
- **POSIX threads** in **libpthread**, a library of its own
  (`Src/user/compat/pthread/pthread.cpp`, `Output/libpthread.a`): only
  programs that start threads link it, with `-lpthread`, `-pthread` (the
  specs turn it into `-lpthread`) or CMake's `find_package(Threads)` and
  `Threads::Threads` (the toolchain file tells FindThreads where
  `pthread_create` is, since its link checks can't link). What the C
  library needs in every program stays in libposix: each thread's record
  and which one runs (`thread_records.cpp`), waiting and the lock on a word (`waiting.cpp`),
  picolibc's locks and `errno` (`libc_locks.cpp`). Ports that call
  pthread functions need it too (`sshd`: libssh's mutexes).
  `pthread_create` takes the stack from the kernel (`threads::allocate_stack`,
  256KB by default, at most `threads::MAX_STACK`, 4MB less a page;
  given back with `release_stack` when the thread is joined or reaped)
  and mallocs a record, puts the thread's block of thread-local storage
  at the top of its stack (below), the record into libpthread's table
  (`thread_table.cpp`, it grows with `realloc`: for
  join and the reaper) and calls `threads::start`
  (placement from `pthread_attr_setplacement_np`, default `HEAVY`,
  `RARELY`, `START_ANYWAY`). The thread's first act is to point `GS` at
  its block and its thread-local record pointer at its record; which
  thread runs is that pointer (none: the main thread), so `pthread_self`
  and `errno` cost one load, no kernel call. Mutexes (normal, recursive,
  error-checking), conditions (a sequence word), read-write locks, once,
  barriers and semaphores are words changed atomically, waited on with
  `wait_while` only when contended. Detached threads are reaped
  (`try_join`) at the next `pthread_create`, `pthread_join` or
  `pthread_detach`; `pthread_exit` in the main thread waits for the
  others, then `exit(0)`. Not: `pthread_cancel`, `pthread_kill`,
  per-thread signal masks, `exit()` from a side thread ending the
  program (it ends only that thread). `pthread_mutex_timedlock` came with
  the port `crosscables` (Groundfloor's `Lockable` waits with a timeout).
- **picolibc** rebuilt `-Dsingle-thread=false -Dstdio-locking=true
  -Derrno-function=__qos_errno`: its locks (one recursive lock for
  malloc, atexit and the environment; one per `FILE`, made on first use
  from a pool of 32, then malloc) are libposix's, on words; `errno` is
  `*__qos_errno()`, which returns the address of libposix's
  `thread_local int` (`libc_locks.cpp`), as glibc's `__errno_location`
  does: each thread's in its block of thread-local storage (below). Code
  built before errno became per thread referred to a global `errno`;
  that symbol is gone, so such a library no longer links (`./ports.sh
  NAME` rebuilds it; `nm LIB | grep ' U errno$'` finds one). Before, it
  was right only on the main thread: OpenSSL's file-descriptor BIO, in a
  side thread, saw 0 for `EAGAIN` and took a non-blocking read for a
  broken connection (the port `crosscables`). Every program now imports the module `threads`
  (`libthreads.so` in the C library's link group).
- **Native TLS** in programs (choice 6B, without the loader: programs are
  static), so `thread_local`, `__thread` and libposix's record pointer
  work in gcc builds: `user.ld` gathers `.tdata` and `.tbss` (`PT_TLS`,
  which QKernel ignores); the runtime (`thread_storage.cpp`,
  `qos/runtime/thread_storage.h`) makes a thread's block from them (i386
  variant II: the variables just below the thread pointer, which points
  at itself) and points `GS` at it (`SET_THREAD_BASE`, then `GS` loaded).
  `crt0` makes the main thread's first thing, on its own frame;
  `pthread_create` at the top of the new stack, and gives its thread
  pointer to `threads::start` (through the runtime's `qos::runtime::threads::start`,
  `qos/runtime/threads.h`: the entry a function, the placement the
  module's enums, the block, the id or nothing), which starts the thread with `GS` on it
  already (QKernel sets the base and loads `GS` as `SET_THREAD_BASE` would,
  before the thread's first instruction): no system call in the thread,
  and no moment in which it runs without. A copy of the program (`fork`)
  starts with its original's `GS` and base (`COPY_PROGRAM`). A thread
  started without one (`thread_pointer` 0) has none and faults on its first
  thread-local variable (`errno`, the C library's locks) unless it makes
  and uses one itself. Shared
  libraries still can't have TLS (the linker refuses `PT_TLS`). `bin/linux`
  shares `GS` with its Linux program (`Docs/LinuxPrograms.md`). So far the
  only thread-local variable in every program is libposix's record pointer
  (a block of 8 bytes). `data/test/tlstest` checks a 66KB block: zeroed and
  initialised variables, one aligned to 64, one from another file, a copy
  per POSIX thread from the template, objects made and destroyed per
  thread, a `threads::start` thread given a block, and `fork`;
  `data/test/gstest` that a thread given a base starts on it, on a shared
  core and on one of its own, and the next one there starts without.
- **Emulated TLS** (`Src/user/runtime/emutls.cpp`, clang builds): a
  variable gets an index on first use; each thread an array of its copies
  under one pthread key (libpthread's functions referred to weakly:
  without it, one array for the one thread), freed at the thread's end after its
  `thread_local` destructors (`__cxa_thread_atexit`; the main thread's run
  at exit).
- **A shared core's tasks** are a table that grows (was `MAX_TASKS`, 8,
  then 32 with threads; no limit since 2026-12-20): threads are tasks
  there too.
- **CPU time**: counted per core (`program.cpp`), so a program running
  on several cores at once adds each core's share.
- **Tests**: `data/test/pthreadtest` (only POSIX calls: a counter under
  a mutex from 5 threads, join results, a queue on a condition with 3
  consumers, once, keys and their destructors, a barrier over 3 rounds,
  `errno`, malloc and printf in 4 threads at once, semaphores ping-pong,
  read-write locks with no torn reads, a timed wait that times out,
  recursive and error-checking mutexes, 100 detached threads reaped, the
  main thread not joinable): 21 checks, at boot and from `sh`.
  `data/test/threadtest` (counting on three cores with
  atomics, exit values, joining twice, joining itself or `MAIN`, a
  thread on a shared core joining one beside it there, `self` on both
  kinds of core, x87 kept across switches, a fault, kernel stacks (an
  overflow faulting, slots reused, at most 64), refused stacks and
  arguments, a thread yielding and one spinning in ring 3 at the end);
  passes with 6 processors, with `SMP=8
  SMP_TOPOLOGY=sockets=1,cores=4,threads=2`, and twice in a row from
  `sh` (the main thread then a task on the shared core).

## What QOS had before threads

| Part | Then |
|---|---|
| A program | one address space, one flow of control, one user stack (1MB below `STACK_TOP`, `qos/kernel/program.h`), one `program::Program` (space, heap end, number, group, limits, libraries, CPU time) |
| Where it runs | an AP of its own (`OWN_CORE`), or as a task on a shared core (`ALLOWED`/`ONLY`, `Docs/Cooperative.md`); never on the BSP |
| Switching | only on shared cores, and only cooperatively (`tasks::yield`, `tasks::rest`); per task: a base stack, a kernel stack (`TSS.esp0`), callee-saved registers, ESP, EFLAGS, CR3, where `EXIT` returns, `program::current`, the x87 state; at most `MAX_TASKS` (8 then, 32 since threads, no fixed number since 2026-12-20) per shared core |
| Timer | the LAPIC timer ticks only on the BSP; the APs get no timer interrupt, so nothing preempts a program |
| System calls | carried out on the BSP (`forwarded_calls`: 16 slots, "as many as programs can run at once, each with one call"); a slot names the calling `Program`; the caller's core rests until its slot is done |
| Identity | `program::current()` (per core) is the program; modules see the program's number (`fs`' mounts, `channels`' streams, `netsockets`, `events`' mailbox: one per program) |
| Memory | the heap only grows (`GROW_HEAP`, `program::grow_heap`: reads and writes `heap_end` without a lock); libraries are mapped at load; nothing is unmapped while the program runs; no TLB shootdown exists (none is needed: a space is active on one core at a time) |
| TLS | none: the loader refuses `PT_TLS`; clang builds use emulated TLS (`Src/user/runtime/emutls.cpp`, one copy per variable); gcc builds have no `thread_local` that works |
| C library | picolibc built `-Dsingle-thread=true -Dthread-local-storage=false -Dnewlib-global-errno=true` (no stdio locks, one global `errno`); since threads: see "Built" |
| C++ | libstdc++ with the single-threaded `gthr-default.h` (no `std::thread`; `std::mutex` does nothing); `-fno-threadsafe-statics` |
| QOS's runtime | the heap (`Src/user/runtime/heap.cpp`) and the streams take no locks |
| POSIX | libposix's `threads.cpp`: `pthread_create` fails with `EAGAIN`; mutexes, keys, once and barriers behave as they do with one thread (before threads: see "Built") |
| Ending | `EXIT` ends the program; an exception ends it; `END` sets `is_ending`, which its core checks at each system call and module call |

## What a thread needs, whatever the choice

- **Its own state**: registers, a user stack, the x87 state and the SSE state,
  an id, a state (running, ready, waiting, ended) and an exit value.
- **A way to start, end and join one.**
- **A way to wait for another thread** (a lock, a condition, a join)
  without spinning on a core that the other thread needs.
- **Per-thread data**: `errno` at least; `thread_local` and `pthread_key`.
- **A runtime that can take concurrent calls**: the heap, streams,
  picolibc's stdio, libposix's descriptor table, `atexit`, static locals.

## Choice 1: who knows about threads

**A. User-level threads only (M:1), in libposix and the runtime.** The
kernel still sees one program. `pthread_create` makes a stack on the heap
and a context, and libposix switches between them (as `swapcontext`
does) wherever a thread would wait: a held mutex, a condition, `join`,
`sched_yield`, `nanosleep`, a blocking read.

- No kernel change, no change to modules, `forwarded_calls` or `tasks`.
- One core for all of a program's threads: no parallelism.
- A thread that waits inside a system call or module call (`EVENT_WAIT`, a
  socket read, terminal input) holds up every thread, unless libposix
  turns such waits into polls with timeouts and switches in between.
- Locks need no atomics (only one thread runs at a time) and switches are
  cheap (no kernel entry).
- Exceptions, `END` and CPU time stay per program, as now.

**B. Kernel threads (1:1).** The kernel knows each thread: a `Thread`
next to `Program`, scheduled as a task is.

- A thread can wait in the kernel while the others go on.
- Parallelism becomes possible (choice 2).
- Touches QKernel (`program`, `tasks`, `usermode`, `syscall`,
  `forwarded_calls`) and every module that keeps state per program and
  may now get two calls at once from it.

**C. Both (M:N).** Kernel threads, with user-level threads scheduled on
top of them by the runtime.

- Cheap switches and waits in the kernel, both.
- The most code; most systems that tried it (Solaris, NetBSD's
  scheduler activations, early Go) moved to 1:1 or to a scheduler in the
  language runtime.

## Choice 2: where a program's threads run (B and C only)

**A. All on the program's own core.** Its threads are tasks on that core,
switched like the tasks of a shared core (`tasks::serve_shared`'s
switch, with the CR3 load skipped: it's the same space).

- `program::current()` stays per core and right, the address space is
  active on one core only, no TLB shootdown, no cross-core races in the
  program's kernel state.
- A program on a core of its own would get a scheduler on that core; a
  program on a shared core adds its threads to that core's tasks.
- No parallelism: threads overlap waits, not computation.

**B. On any core the program may use.** A thread is placed like a
program (`cpu::claim_idle` with the program's `Sharing`, or a shared
core's task list).

- Parallelism across cores.
- One address space is active on several cores at once, which brings:
  - **TLB shootdown** (an IPI to every core running the space, as
    `cpu::run_on_all` does, but only to those cores) for every unmap
    while the program runs. Today nothing is unmapped then; `munmap`, a
    heap that shrinks or unloading a library later would need it.
  - **Page table changes from two cores at once** (two threads in
    `GROW_HEAP`, or one growing while another faults): a lock per space
    around `heap_end` and the tables.
  - **Cores to claim**: a thread takes a core as a program does, so a
    program with 4 threads on own cores takes 4 APs (the E-350 has one).
- `program::current()` becomes "the program of the thread running here".

**C. Chosen per thread.** A thread start says where it may run, the same
`Sharing` modes a program has (`OWN_CORE`, `ALLOWED`, `ONLY`), or "with
its program" (option A).

- The program decides whether it wants parallelism.
- Brings everything of B as soon as one thread runs elsewhere.

## Choice 3: switching between a program's threads

**A. Cooperative**, as shared cores are now (`Docs/Cooperative.md`): a
thread runs until it waits or yields.

- Fits the existing `tasks` code and its yield points.
- On one core (choice 2A) user locks need no atomics, and a thread can't
  be interrupted halfway through anything.
- A thread that computes without waiting holds up its siblings on that
  core.

**B. Preemptive**: a timer interrupt switches threads.

- The APs would need the LAPIC timer (today only the BSP has one).
- A switch can come anywhere in ring 3, so every user lock needs atomics
  (they do anyway with choice 2B).
- In ring 0 nothing changes: system calls, module calls and handlers run
  with interrupts off, so a switch happens only from ring 3 or at a
  yield point.
- Raises the question for programs as well: a timer on the APs could
  preempt programs on shared cores too, which `Docs/Cooperative.md`
  decided against.

**C. Cooperative between programs, preemptive between one program's
threads**: the timer switches only to a sibling thread.

## Choice 4: how a thread waits for another

**A. A futex-like pair of system calls**: `WAIT(address, expected,
timeout)` (rest while the 32-bit word at `address` still holds
`expected`) and `WAKE(address, count)`. The runtime builds mutexes,
conditions, semaphores, `join` and `once` on them with atomics, the
fast path never entering the kernel.

- Small in the kernel: a table of waiters keyed by (space, address).
- The same thing Linux, the BSDs (`_umtx_op`) and Windows (`WaitOnAddress`)
  offer; libc++/libstdc++ atomic waits map onto it.
- Locks live in user memory, so the kernel trusts nothing in them.

**B. Kernel objects**: `MUTEX_CREATE`, `LOCK`, `UNLOCK`, `CONDITION_WAIT`
and so on, with handles.

- Simpler user code, every operation a system call (forwarded to the BSP
  from an AP: slow for a mutex taken often).
- A table per program and its cleanup at exit.

**C. Events** (`qos/modules/events.h`): a thread waits on a mailbox and
another publishes.

- Exists already, but there's one mailbox per program, 32-byte messages
  and fixed tables (16 mailboxes in all): a mailbox per thread runs out
  fast, and a lock is no message.

**D. Spin with yield** in the runtime (atomics, then `YIELD` with a time),
no new call.

- Nothing in the kernel; waits cost CPU time and add latency (the yield's
  time); works only if the holder runs on another core or the yield gives
  the core to it.

With user-level threads (choice 1A) none of these is needed: libposix
switches to another thread instead of waiting.

## Choice 5: the user stacks

**A. The program allocates them** (from its heap, as `pthread_attr_setstack`
allows), and passes the top to the thread start.

- No kernel memory layout change.
- Heap pages are `NO_EXECUTE` (fine for a stack) but there's no guard page:
  an overflow runs into the neighbouring heap memory silently, unless the
  kernel gains a call that unmaps one page (and then a shootdown with
  choice 2B).

**B. The kernel maps them** in a stack area of the program's space, each
with an unmapped guard page below it, as `stacks::allocate` does for kernel
stacks.

- Overflows fault, as the main stack's does.
- Needs room: the area between `LIBRARY_END` and the main stack is the
  main stack's growth room (`RLIMIT_STACK`'s maximum); options are a slice
  of the heap area (`HEAP_START`..`HEAP_END` is 3GB; a lower `HEAP_END` for
  stacks), a slice of the library area, or stacks counting against
  `RLIMIT_STACK`.
- Freed when the thread is joined or, detached, when it ends: an unmap
  (a shootdown with 2B), or kept mapped for the next stack in the same
  place (no unmap, no shootdown; the memory stays the program's until it
  ends).

Built: B, kept mapped, in a slice of the heap area (`HEAP_END` lowered
from `0xD0000000` to `0xC0000000`, the default `RLIMIT_DATA` with it).

## Choice 6: thread-local storage and `errno`

**A. Emulated TLS everywhere**: `emutls.cpp` keeps a table per thread
(keyed by the thread id), and `errno` becomes a function that returns this
thread's (picolibc with `-Dnewlib-global-errno=false` and its
`__errno()` hook, or its TLS `errno` through emutls).

- No kernel or loader change, works for clang builds already compiled
  with `-femulated-tls`.
- gcc builds would need `-femulated-tls` too (in the specs,
  `tools/make_toolchain.sh`); every access is a call.

**B. Native TLS (i386 variant II)**: the loader accepts `PT_TLS`; each
thread gets a block with the TLS image and a self pointer, and `GS` points
at it (a GDT entry per core whose base is set at every switch, or an
LDT per program; `%gs:0` holds the address).

- What gcc and clang emit by default for i686 (`-mtls-dialect=gnu`), the
  fastest access, picolibc's `-Dthread-local-storage=true` works with it.
- Loader work (the program's and each library's TLS segment, static TLS
  offsets, `R_386_TLS_*` relocations in the linker), a GDT entry write per
  switch, and `GS` saved and restored in every entry stub (which load
  only DS/ES now).

**C. No TLS, `errno` per thread only**: keep refusing `PT_TLS`, make
`errno` a per-thread variable through a runtime pointer (`__errno()`).

- Least work; `thread_local` in C++ keeps not working with gcc.

**B is built**, without the loader's part (`Built` above, "Native TLS"),
and its `GS` part serves Linux programs too (`Docs/LinuxPrograms.md`): the system call `SET_THREAD_BASE`
sets the calling thread's base in its processor's GDT (one per processor,
`gdt::THREAD_DATA`) and returns the selector for `GS`. The entry stubs needn't
save `GS`: QKernel and the modules never use it, so it stays as it is through
calls and interrupts. Only a switch between tasks on a shared core changes
it, and `tasks::run_task`/`switch_out` keep it with its base, next to the x87
state (`usermode::thread_data`). A program or thread starts with base 0
(`usermode::run`), and the runtime gives it its block. `data/test/gstest`
tests it on shared cores and cores of their own.

## Choice 7: what ends what

- **`exit()` or `main` returning**: POSIX ends every thread. The
  alternatives: the same; or the program lives on until its last thread
  ends (as a thread that returns from its function does).
- **`EXIT` from a thread** (`pthread_exit`): ends the thread only; the
  last thread's end ends the program.
- **An exception in a thread**: the whole program, as now (POSIX), or only
  the thread (the program gets told, e.g. an event).
- **`END`**: every thread. With choice 2B the other cores must be stopped
  while they may sit in ring 3: an IPI (as `run_on_all`) whose handler
  ends the thread there, or waiting until each one's next system call
  (today's `is_ending` check; a thread that never calls the kernel then
  never stops).
- **Unload**: the space, libraries, events, mounts and streams go when the
  last thread is gone, not at the first `EXIT`.

## Choice 8: the processor's topology (Hyper-Threading and the like)

For programs QOS treats every processor the MADT lists as an equal core:
`cpu::claim_idle` takes the first free one that fits (threads are placed by
topology: "Built"). Real processors aren't that flat, and once a program has
several threads (choice 2B or 2C), where each one runs starts to matter.

### What processors share

| Kind | What it is | What the processors share | Where |
|---|---|---|---|
| **SMT** (Intel Hyper-Threading, AMD SMT since Zen) | two (some Xeon Phi: four) logical processors on one core | execution units, L1 and L2 caches, TLBs, branch predictors; each gets roughly 50-70% of a core when both are busy | most Intel cores since Nehalem, AMD Zen |
| **Cluster multithreading** (AMD Bulldozer to Excavator) | a "module" of two integer cores | the FPU/SIMD unit, the front end, L2 | AMD FX, A-series APUs of 2011-2017 |
| **Cores sharing an L3** (AMD CCX/CCD, Intel tiles) | groups of cores on one cache | the L3; between groups, a cache line crosses the interconnect (2-3 times the latency) | Zen, server parts |
| **Hybrid cores** (Intel P- and E-cores, ARM-style big.LITTLE) | fast and slow cores in one package | the L3 (E-cores also share an L2 in clusters of 4) | Intel since Alder Lake |
| **NUMA nodes** | sockets or dies with their own memory | nothing close: memory on another node is slower | multi-socket and some single-socket servers |

The E-350 (Bobcat) has two cores, no SMT, no shared FPU, an L2 per core:
none of this applies to it. A host with `-cpu host` under KVM does show its
SMT if QEMU is told the topology (`-smp 6,sockets=1,cores=3,threads=2`),
and QEMU can't emulate hybrid cores.

### Finding the topology (needed for every option but A)

- **CPUID leaf 1**: `EBX[23:16]` logical processors per package, `EDX`
  bit 28 (HTT: more than one logical processor per package, *not* "has
  SMT").
- **CPUID leaf 0xB** (Intel; AMD since Zen 2) and **0x1F** (Intel's newer
  levels: module, tile, die): per level, the number of APIC ID bits it
  takes. An APIC ID then splits into package / core / SMT thread: two
  processors whose IDs differ only in the SMT bits are siblings. This is
  the x2APIC ID; the MADT's 8-bit IDs are the same for small systems.
- **AMD**: `0x80000008 ECX` (cores per package, the APIC ID bits they
  take), `0x8000001E` (core or compute unit ID and threads per core;
  on Bulldozer the module).
- **Caches**: leaf 4 (Intel) or `0x8000001D` (AMD): per cache level, how
  many logical processors share it (its APIC ID bits), so "who shares my
  L2 / L3" without a table of models.
- **Hybrid**: leaf `0x1A` `EAX[31:24]`: core type (`0x40` Core = P,
  `0x20` Atom = E); leaf 6 and the HFI table (Intel Thread Director:
  per-core performance and efficiency classes that change at run time).
- **NUMA**: the ACPI SRAT (which processor and which memory belong to
  which node) and SLIT (distances); QKernel doesn't read them so far.
- Each AP reads its own leaves when it starts (`smp`), since CPUID
  describes the processor that runs it, and stores the result in its
  `cpu::Cpu` (built: `qos/kernel/topology.h`, `Kernel.md` "Topology":
  package, core, thread, L2 and L3 group, core type; not the NUMA node);
  programs read it through `cpus::topology` (`bin/lscpu`).
- **Limit**: the MADT reader keeps 256 processors (`acpi::Madt`), as many as
  there are 8-bit APIC IDs.

### Options

**A. Ignore it**, as now: every logical processor is a core.

- No code. A program's two threads may land on two siblings and run at
  perhaps 60% each while a whole core stays idle, or on two L3 groups and
  pay the cross-cluster latency on every shared lock.
- Programs on own cores (`OWN_CORE`) already get a sibling as "their own
  core", sharing it with another program without knowing.

**B. Spread first**: `claim_idle` prefers a processor whose sibling(s) are
idle, and takes a sibling only when every core has a busy thread (what
Linux's scheduler does by default).

- Best throughput for unrelated programs and for compute threads.
- Needs the topology and a "core is busy" view; nothing else changes.

**C. Pack a program's threads together**: its threads go on siblings of
one core (or one L2/L3 group) first.

- Shared caches: data passed between the threads stays in L1/L2, a lock
  moves between siblings at L1 speed, a TLB shootdown (choice 2B) reaches
  fewer, nearer cores.
- Each thread computes slower than on a core of its own; good for threads
  that mostly hand work to each other, bad for threads that each compute.

**D. One program per physical core**: siblings are never given to two
different programs (Linux's "core scheduling", OpenBSD turning SMT off).

- Closes the cross-thread side channels (L1TF, MDS, Spectre v2 across
  siblings, port contention) between programs; QOS's only boundary is
  ring 0/ring 3 and one program from another, so this decides whether
  two programs on siblings can read each other's secrets.
- A program's own threads may still share a core (it can't attack
  itself); a lone thread leaves its sibling idle.

**E. Siblings for latency**: give a latency-sensitive program (`probed`,
a network daemon) a core whose sibling stays idle or runs only things
that wait.

- Steady response times (the sibling's work no longer steals execution
  units).
- A core spent on one program.

**F. Per core type** (hybrid): a thread start or a program start says
"performance" or "efficiency", or the kernel places compute threads on
P-cores and waiting ones on E-cores, possibly moving them (Thread Director
hints).

- Moving a thread between cores means choice 2B's machinery and a way to
  move a task (QOS's tasks never move today).
- The shared AP 1 (`Docs/Cooperative.md`), where everything that mostly
  waits runs, fits an E-core naturally.

**G. NUMA-aware**: a program's memory from its node's frames, its threads
on that node's processors.

- `frames` (QKernel) would need a free list per node; the machines QOS
  runs on so far have one node.

These can be combined (B for unrelated programs with C for a program's own
threads; D with any of them).

### Placement hints from the program

The kernel can't see whether two threads pass data to each other or each
compute on their own; the program knows. A thread start in QOS's own
interface (`qos/runtime/`, the system call behind it) could carry that.
POSIX has nothing for it (`pthread_create` takes only attributes such as
the stack size), so it would be QOS's own, with at most a non-portable
attribute in libposix.

What others offer:

| System | What it says | Effect |
|---|---|---|
| OpenMP `proc_bind(close / spread / primary)`, `OMP_PLACES=threads/cores` | a team's threads near each other, spread out, or with the first | the runtime pins them to places |
| macOS `THREAD_AFFINITY_POLICY` | an affinity tag: threads with the same tag share an L2, different tags not | a hint; ignored on Apple silicon |
| Windows `SetThreadIdealProcessor`, CPU sets, `SetThreadAffinityMask` | a preferred processor, a soft set, a hard mask | soft, soft, binding |
| Linux `sched_setaffinity`, `pthread_attr_setaffinity_np` | a set of processors | binding; the program has to know the topology (hwloc) |
| Linux core scheduling (`prctl(PR_SCHED_CORE)`) | a cookie: only tasks with the same one share a core's siblings | binding, for security |
| Intel Thread Director / HFI | the hardware classifies the running code | a hint to the OS for P- or E-cores |

Shapes it could take in QOS:

- **A relation to another thread**: `NEAR(thread)` (shares data with it:
  a sibling, else the same L2/L3 group), `APART(thread)` (independent:
  another core), or nothing (the kernel picks). Says what the program
  knows, not the machine's layout, so it means something on every
  machine.
- **A group tag** (macOS-like): threads with the same tag are kept close,
  different tags apart. Fits a program with a few teams of threads.
- **The kind of work**: `COMPUTE` (wants a whole core), `WAITS` (mostly
  waits: a shared core or a busy sibling is fine), `MEMORY` (waits on
  memory: a sibling loses little). The kernel turns it into a place; on
  hybrid cores it also picks P or E.
- **Explicit processors**: a set of processor numbers, with a call that
  describes the topology (package, core, thread, cache groups, core type).
  Most control; the program does the work and is tied to the machine.

Questions each shape raises:

- **Binding or a hint**: when the wanted sibling is busy or taken, does the
  thread wait, fail (as `ONLY` does now), or go elsewhere (as `ALLOWED`)?
  The existing `Sharing` modes are the same question for programs.
- **Machines without the feature**: on the E-350 (no SMT, one AP) every
  hint ends up in the same place; on a host with SMT but QEMU given none,
  `NEAR` means "same L3" at most.
- **pthreads**: libposix could map a non-portable attribute
  (`pthread_attr_setaffinity_np`, or a QOS one) onto the same thing;
  plain `pthread_create` gets the kernel's default (option A, B or C
  above).
- **Later changes**: a hint fixed at the start, or one a thread can change
  while it runs (moving a running thread needs the machinery of choice 2B
  and option F).

### Details that change with SMT whatever the option

- **Waiting**: a spinning sibling takes execution units from the one doing
  work. Every spin loop needs `pause` (QOS's spin locks, any user lock of
  choice 4D), and an idle processor should `hlt` (it does: `cpu::halt`) or
  `mwait` rather than spin. `mwait` with a hint also lets a core go into a
  deeper C-state once both its threads do.
- **Shared cores**: whether AP 1 (always shared) is the BSP's sibling
  decides whether the system's waiting tasks share a core with the
  kernel's work; the APs are numbered in starting order, not by topology.
  In QEMU with threads (`SMP_TOPOLOGY=...,threads=2`) it is: the MADT
  lists the BSP's sibling first, so AP 1 shares the BSP's core. Choosing
  the shared AP by topology (the BSP's sibling on purpose, or a core of
  its own) is one of the options.
- **Performance counters**: with SMT on, Intel's general counters 4-7
  belong to the sibling (`Docs/Perf.md`); per-thread counting (`Perf.md`
  milestone 5) has to save them per thread, and a thread moved to a
  sibling sees different counters.
- **CPU time**: a thread's cycles on a busy SMT core aren't a core's worth
  of work; `tasklist` would show the same time for half the work. Options:
  leave it (Linux does), or report whether the sibling was busy.
- **TLB shootdown** (choice 2B): siblings share the TLB, so one IPI per
  core is enough when both run the same space; a flush there affects the
  sibling's entries for other spaces only if PCIDs or global pages are
  used (QOS uses neither).
- **Turning SMT off**: a setting in `startup` (like `SHARED_AP`) that
  leaves every second thread unstarted gives option D for everything,
  at the cost of those processors.

## Changes either kernel path (1B/1C) brings

- **`Program` and `Thread` apart**: `Program` keeps the space, heap,
  limits, libraries, number, group, parent; a `Thread` gets the stacks,
  the saved state, the FPU area, the TLS base, its id, state and exit
  value. `program::current()` stays the program; `thread::current()` is
  new; `program::Usage` (CPU time) per thread, summed per program.
- **`forwarded_calls`**: a slot per running thread, not per program (16
  now); the slot names the thread, so the BSP's `act_for` sets both.
- **Modules with state per program** may get two calls at once from one
  program (only with 2B; with 2A they come one at a time from one core but
  can interleave at yield points, as two programs' calls on a shared core
  already do): `channels`' streams (two threads writing one terminal),
  `fs`' descriptor and mount tables, `netsockets`' sockets (two threads
  on one socket), `events`' single mailbox per program.
- **`tasks`**: the task table, `free_ended`; the CR3 reload
  skipped for a sibling.
- **Kernel stack room**: the stack area is 8MB; a task takes a guard page,
  2 pages of base stack and 4 of kernel stack (28KB), so a few hundred
  threads in all.
- **`tasklist`/`programs::info`**: threads per program, CPU time per
  thread.
- **The exception line**: names the thread as well as the program.
- **`probed`** (the remote control) to list a program's threads.

## Changes in the runtime and libraries, any path

- **The heap** (`heap.cpp`): a lock (with 1A: none needed if switches only
  happen at waits; with 1B/1C: a lock, per-thread caches if it's hot).
- **Streams**: a lock per stream, so two threads' lines don't interleave
  mid-line.
- **picolibc**: rebuilt with `-Dsingle-thread=false` (its stdio and
  `malloc` locks: `__retarget_lock_*`, which libposix supplies on its
  mutexes) and per-thread `errno` (choice 6).
- **libstdc++**: `gthr-posix.h` instead of `gthr-default.h` for
  `std::thread`, `std::mutex`, `std::condition_variable` on libposix's
  pthreads, and `-fthreadsafe-statics` (static locals guarded,
  `__cxa_guard_acquire` from libsupc++).
- **libposix**: the real `pthread_*` and semaphores; `threads.cpp`'s
  one-thread versions stay for programs that don't link threads, or go.
- **`atexit`, `emutls`, libposix's descriptor table**: guarded.

## Combinations

These go together without contradicting each other; others are possible.

| | User-level only | Kernel threads on one core | Kernel threads across cores |
|---|---|---|---|
| Choices | 1A | 1B, 2A, 3A, 4A or 4D, 5A or 5B, 6A or 6C | 1B, 2B or 2C, 3A or 3B, 4A, 5B, 6A or 6B |
| Kernel change | none | `Thread`, sibling tasks, a slot per thread, thread start/exit, `WAIT`/`WAKE` | the same, plus TLB shootdown, a lock per space, stopping other cores, cores claimed per thread |
| Parallel computation | no | no | yes |
| A wait in the kernel blocks the program | yes (unless libposix polls) | no | no |
| User locks need atomics | no | no (with 3A) | yes |
| Fits the E-350 (one AP) | yes | yes | only as "one core" in practice |
| Topology (choice 8) matters | no (one core) | only for where the program goes | yes: siblings, L3 groups, core types |
| What it would run | ported code that uses pthreads for structure (Neovim's libuv worker threads, Groundfloor/Jumpropes, `PosixSockets.md`) | the same, plus threads that block in sockets or `EVENT_WAIT` | the same, plus work split over cores |

## Testing, whichever is chosen

- A test program (into `TEST_PROGRAMS`, `data/test/`) with N threads that
  each count into a shared counter under a mutex, check the total, and keep
  a floating point value across their switches (as `yieldtest` does).
- Join and exit values; `pthread_exit` from the main thread; `exit` from
  a side thread ending the rest.
- `errno` and a `thread_local` that differ per thread.
- A thread that waits in `EVENT_WAIT` or a socket read while another
  prints (1B/1C).
- With 2B: two threads on two cores growing the heap at once; `END` of a
  program with a thread spinning in ring 3 on another core.
- With choice 8: QEMU with a topology (`-smp 8,sockets=1,cores=4,threads=2`)
  and a check that the APIC IDs split into the cores and threads QEMU was
  given; two compute threads placed apart (B) or together (C) and their
  times compared under `-cpu host` on a host with SMT.
- `SMP=2` (one shared AP) and the default 6 processors; then the E-350.

## Open questions

- With SMT, is a sibling "a core" for `OWN_CORE`, or does `OWN_CORE`
  mean a whole physical core?

- QKernel's tables have no fixed size (since 2026-12-20: threads, waiters,
  tasks, programs; `qos/kernel/growing_table.h`). A program's threads are
  limited by its `RLIMIT_NTHR` (`qos/abi/limits.h` `THREADS`, NetBSD's
  name: the threads it runs at once, its first included; unlimited by
  default; `threads::start` refuses one more, `pthread_create` gives
  `EAGAIN`; `data/test/rlimtest`). What stays fixed: a
  program's thread stacks (`threads::MAX_STACKS`, 64 slots of 4MB in
  `0xC0000000`..`0xD0000000`, `qos/kernel/program.h`), the kernel's stack
  area (`qos/kernel/stacks.h`: 8MB, 28KB a task) and its list of freed
  stack slots (`FREED_SLOTS`, 64).
- Should the BSP's single queue for system calls stay, when one program
  can have several calls outstanding at once?
- `fork`: refused for a program with threads (`Docs/StartingPrograms.md`,
  "Copies of a program"); `pthread_atfork` asks about it.
- Signals per thread (`pthread_kill`, `pthread_sigmask`): libposix's signal
  table is per program, and QOS delivers only what `raise` raises.
