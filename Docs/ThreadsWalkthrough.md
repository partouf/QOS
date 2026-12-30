# Threads: a walk through the code

How threads in programs work as built: what happens, in which file, on
which core, and why it is done that way. `Threads.md` says what is built
and decided; this document follows the code.
Line links point at the functions as they are when this was written; the
function names are the stable part.

## The interface in one look

`qos/modules/threads.h` (QKernel's module `threads`, open to programs,
`target_link_libraries(NAME PRIVATE threads)`):

| Export | What it does | Where it runs |
|---|---|---|
| `start(entry, argument, stack_top, thread_pointer, work, shared_memory, if_unmet)` | starts `entry(argument)` in ring 3 on the program's stack, with `GS` (`FS` in 64-bit programs) on its block of thread-local storage (`thread_pointer`; 0: none); its id, or `FAILED` (also for a `nullptr` argument) | the caller's core asks, the boot processor places and starts |
| `exit(value)` | ends the calling thread (a returning thread function comes here with 0) | the caller's core |
| `join(thread, exit_value)` | waits for a thread to end, its exit value, frees its slot | the caller's core, waiting without using it |
| `self()` | the calling thread's id, `MAIN` (0) in the first thread | the caller's core |
| `info(program, index, out)` | a program's threads one by one (`ThreadInfo`), for `ftasklist` | the caller's core |
| `allocate_stack(size)`, `release_stack(top)` | a stack in a 4MB slot of the program's thread stack area, never-mapped pages below it (an overflow faults), and the slot given back (its pages kept for the next stack: `Kernel.md`, "Thread stacks") | the boot processor (it maps the pages) |

Programs start one through the runtime (`qos/runtime/threads.h`), which
takes C++'s types (a function, the placement's enums, the block) and gives
the id or nothing; the export itself takes numbers, as every export does:

```cpp
void work(void *argument) { ... }	// returning ends the thread with 0; argument: not nullptr
const auto stack_top = threads::allocate_stack(65536);	// 0: none
const auto block = qos::runtime::thread_storage::make(stack_top);	// its thread-local storage at the top
const auto thread = qos::runtime::threads::start(&work, argument, block,
	{.work = threads::Work::HEAVY, .if_unmet = threads::IfUnmet::WAIT});
std::uint32_t exit_value;
threads::join(*thread, std::span<char>{reinterpret_cast<char *>(&exit_value), sizeof(exit_value)});
threads::release_stack(stack_top);	// the thread has left it
```

## Where the code lives

```mermaid
flowchart TB
    subgraph ring3["Ring 3: the program"]
        P["program code<br/>threads::start / join / self / exit"]
        T["trampoline page 0xDFF00000<br/>mov eax, Id; int 0x81; ret"]
    end
    subgraph qk["QKernel (ring 0)"]
        MOD["threads_module.cpp<br/>exports: ABI ↔ kernel types"]
        THR["threads.cpp<br/>table, placement, run_thread,<br/>join, end_all, current thread"]
        FWD["forwarded_calls.cpp<br/>call(work, argument): work on the BSP"]
        TSK["tasks.cpp<br/>shared cores' scheduler,<br/>Waiter: prepare / wait / wake"]
        CPU["cpu.cpp<br/>claim, run_on, serve, halt"]
        PRG["program.cpp<br/>run_from, current program,<br/>CPU time per core"]
        USR["usermode.cpp + usermode.inc<br/>enter_user, exit, end_if_asked"]
        IRQ["irq.inc + irq.cpp<br/>END_VECTOR with the interrupted CS"]
        RUN["programs/detail/starting.cpp<br/>a program's end calls end_all"]
    end
    P --> T --> MOD --> THR
    THR --> FWD
    THR --> TSK
    THR --> CPU
    THR --> PRG --> USR
    IRQ --> USR
    RUN --> THR
```

| File | What it holds for threads |
|---|---|
| `Src/cpp/include/qos/modules/threads.h` | the interface for programs: the exports, `Work`, `SharedMemory`, `IfUnmet`, `FAILED`, `MAIN` |
| `Src/cpp/kernel/modules/threads_module.cpp` | the exports only: checks the numbers, turns them into enums, copies the exit value out |
| `Src/cpp/include/qos/kernel/threads.h` | `Thread`, `State`, `Request`, the kernel functions |
| `Src/cpp/kernel/processors/threads/` | everything else: `threads.cpp` starting, running, joining, waiting, ending; `detail/thread_table` the table and the waiters; `detail/placement` placement |
| `Src/cpp/kernel/processors/tasks.cpp` | shared cores; `Waiter` and `BLOCKED` for waiting |
| `Src/cpp/kernel/syscalls/forwarded_calls.cpp` | `call()`: kernel work from a module call done on the boot processor |
| `Src/cpp/kernel/programs/program.cpp` | `run_from()` (a program from any entry point), CPU time per core |
| `Src/include/irq.inc`, `Src/cpp/kernel/interrupts/irq.cpp` | `END_VECTOR`, and what the CPU pushed handed to `irq_handler` |
| `Src/user/compat/pthread/pthread.cpp` | libpthread (`-lpthread`): POSIX threads, locks and semaphores on the module (Walk 6) |
| `Src/user/compat/posix/threads/thread_records.cpp`, `waiting.cpp`, `libc_locks.cpp` | libposix, in every program: which thread runs, waiting on a word, picolibc's locks and `errno` |
| `Src/user/threadtest/`, `Src/user/pthreadtest/` | the test programs (`data/test/threadtest`: the module directly; `data/test/pthreadtest`: POSIX only) |

## The data

```mermaid
classDiagram
    class Thread {
        State state
        uint32 id
        Program* program
        uintptr entry
        uintptr argument
        uintptr user_stack_top
        uintptr thread_base
        uint32 cpu
        uint32 exit_value
        Waiter* joiner
    }
    class Program {
        Space space
        uint32 number
        uint32 is_ending
        Usage* usage
        Waiter* threads_ended
    }
    class Waiter {
        uint32 cpu
        Task* task
        bool woken
    }
    Thread --> Program : program
    Thread --> Waiter : joiner
    Program --> Waiter : threads_ended
```

- **The fields**: `id` 1, 2, ... in start order, never reused (0 in a
  free slot); `user_stack_top` is ESP at entry (below the first frame);
  `cpu` the core it runs on; `joiner` the `join` waiting for it;
  `is_ending` is read and written atomically; `Usage` holds only the
  cycles summed; `threads_ended` is where `end_all` waits; a `Waiter`'s
  `task` (a pointer to its task) is `nullptr` when the core waits as a
  whole.
- **The table** (`threads.cpp`: `GrowingTable<Thread>`,
  `qos/kernel/growing_table.h`, every program's together) has no fixed
  size: a slot is a block of its own on the kernel heap, made when no slot
  is free and never moved or freed (cores keep pointers to it); all zero is
  a free slot. The waiters' tables and a shared core's tasks are the same
  kind.
- **A thread keeps no stacks or registers of its own.** It runs either as
  a task on a shared core (the task has the base stack, the kernel stack,
  the saved registers and the x87 state) or as the work of a core of its
  own (that core's stack and its `usermode` kernel stack). Nothing is kept
  twice.
- **The main thread has no slot.** It is the program's first flow, run by
  `run_on_this_core` (`programs/detail/starting.cpp`) as before; `self()` gives it `MAIN`.

The states of a slot:

```mermaid
stateDiagram-v2
    [*] --> FREE
    FREE --> STARTING : take_slot on the BSP, table lock
    STARTING --> FREE : no place, no room or a bad stack
    STARTING --> RUNNING : handed to its core, a task or a claimed core
    RUNNING --> ENDED : run_from returned, joiner and end_all woken
    ENDED --> FREE : join collects it, or its program's end_all
```

## Walk 1: starting a thread

```mermaid
sequenceDiagram
    autonumber
    participant Prog as program (ring 3, core A)
    participant Mod as threads::start export (core A)
    participant Thr as qos::threads::start (core A)
    participant BSP as boot processor
    participant Core as target core B

    Prog->>Mod: call trampoline → int 0x81
    Mod->>Mod: check work / shared_memory / if_unmet
    Mod->>Thr: Request
    loop until placed, refused, or the program ends
        Thr->>BSP: forwarded_calls::call(place_and_start, &placement)
        Note over Thr: core A rests (tasks::rest):<br/>a shared core runs its other tasks
        BSP->>BSP: check stack and entry, take_slot,<br/>place_as_asked / place_anywhere
        alt placed
            BSP->>BSP: write the first frame on the user stack
            BSP->>Core: tasks::add (shared) or cpu::run_on (own)
            BSP-->>Thr: id
        else not met, WAIT
            BSP-->>Thr: UNMET → rest, ask again
        end
    end
    Thr-->>Prog: id or FAILED
    Core->>Core: run_thread → program::run_from → enter_user
    Core->>Prog: entry(argument) in ring 3 on core B
```

Step by step:

1. **The export** ([`threads::start`](../Src/cpp/kernel/modules/threads_module.cpp#L17))
   rejects numbers outside the enums and builds a `Request`.
2. **The caller's side** ([`qos::threads::start`](../Src/cpp/kernel/processors/threads/threads.cpp#L183))
   notes the caller's core (placement is relative to it) and hands
   `place_and_start` to the boot processor with
   [`forwarded_calls::call`](../Src/cpp/kernel/syscalls/forwarded_calls.cpp#L147).
   Why the BSP: starting allocates (task stacks in `tasks::add`, the
   kernel stack in `usermode::prepare`), and both are documented as
   boot-processor-only: page tables have no lock. `call()` uses the same
   slots as forwarded system calls; the BSP carries the work out with the
   caller's address space active and the caller as `program::current()`,
   so `place_and_start` can check and write the caller's stack.
3. **On the BSP** ([`place_and_start`](../Src/cpp/kernel/processors/threads/threads.cpp#L81)):
   - checks: `stack_top` 16-byte aligned and the 20 bytes below it
     writable by the program, `entry` readable, the exit trampoline found;
   - [`take_slot`](../Src/cpp/kernel/processors/threads/detail/thread_table.cpp#L47): a free slot,
     `STARTING`, the next id, under the table lock, refused if the
     program is ending (so `end_all` never misses a thread being started);
   - placement (the next section);
   - the first frame, then the hand-over:
     [`tasks::add`](../Src/cpp/kernel/processors/tasks.cpp) for a shared core,
     [`cpu::run_on`](../Src/cpp/kernel/processors/cpu.cpp#L178) for a claimed one.
4. **On the target core** ([`run_thread`](../Src/cpp/kernel/processors/threads/threads.cpp#L42)):
   sets this core's running thread (`swap_running`), then
   [`program::run_from`](../Src/cpp/kernel/programs/program.cpp#L393), which sets
   the running program, starts counting its CPU time and enters ring 3
   through `usermode::run` → `enter_user` (`usermode.inc`).

### The first frame

The program gives a stack; the BSP writes three words below its top, so
that `entry` starts as if it had been called, and its `ret` lands in
`threads::exit` with 0 as the exit value:

```
 stack_top ─────────────►┌──────────────────────────┐  (16-byte aligned)
                         │ (not written)            │  top - 4
                         │ (not written)            │  top - 8
                         │ 0                        │  top - 12  exit value threads::exit reads
                         │ argument                 │  top - 16  entry's parameter (16-byte aligned, as the ABI wants)
 ESP at entry ──────────►│ trampoline(threads::exit)│  top - 20  entry's return address
                         └──────────────────────────┘
```

When `entry` returns, `ret` pops the trampoline's address; the trampoline
does `int 0x81` with ESP at `top - 16`, and a module call reads its
arguments from `ESP + 4`, so `threads::exit` gets the 0 at `top - 12`.
In the 64-bit image the frame is three 8-byte words from `top - 24` on: the
address of a stub that calls `threads::exit` with 0, the argument (which
also goes into `RDI`, where `entry` takes it) and 0.
No code in the program is needed for a thread to end: the trampoline page
is mapped in every program.

## Walk 2: placement

The program answers three questions; the kernel picks the place
([`place_as_asked`](../Src/cpp/kernel/processors/threads/detail/placement.cpp#L62),
[`claim_core`](../Src/cpp/kernel/processors/threads/detail/placement.cpp#L43),
[`least_busy_shared`](../Src/cpp/kernel/processors/threads/detail/placement.cpp#L27),
[`place_anywhere`](../Src/cpp/kernel/processors/threads/detail/placement.cpp#L71)):

```mermaid
flowchart TD
    S([place_and_start]) --> W{Work?}
    W -- LIGHT --> SM1{SharedMemory?}
    SM1 -- RARELY --> L1["least busy shared core<br/>with room (any)"]
    SM1 -- OFTEN --> L2{"caller's own core<br/>shared and has room?"}
    L2 -- yes --> L2Y[a task beside the caller]
    L2 -- no --> UNMET
    L1 -- none --> UNMET
    W -- HEAVY --> SM2{SharedMemory?}
    SM2 -- RARELY --> H1["claim a free unshared core,<br/>farthest first:<br/>nothing shared → same L3 → same L2 → sibling"]
    SM2 -- OFTEN --> H2["claim a free unshared core,<br/>nearest first:<br/>SMT sibling → same L2 → same L3<br/>(nothing shared does not count)"]
    H1 -- none --> UNMET
    H2 -- none --> UNMET
    UNMET{{not met}} --> U{IfUnmet?}
    U -- START_ANYWAY --> A["place_anywhere:<br/>HEAVY: a free own core, else a shared one<br/>LIGHT: a shared core, else an own one"]
    A -- none --> F([FAILED])
    U -- FAIL --> F
    U -- WAIT --> R(["UNMET to the caller:<br/>it rests 1 ms and asks again<br/>(gives up when the program is ending)"])
    L1 --> OK([placed])
    L2Y --> OK
    H1 --> OK
    H2 --> OK
    A --> OK
```

- **Nearness** ([`nearness`](../Src/cpp/kernel/processors/threads/detail/placement.cpp#L18)) compares
  the cores' `topology::Place`: same `core_id` (SMT siblings) 3, same L2
  2, same L3 1, else 0. An unknown cache id (`topology::NONE`) never
  counts as shared.
- **Claiming a specific core** is [`cpu::claim`](../Src/cpp/kernel/processors/cpu.cpp#L151):
  the same compare-and-swap `IDLE → CLAIMED` as `claim_idle`, for one
  core; it refuses the BSP and shared cores.
- **Programs start where?** Unchanged: programs still go through
  `programs::start`. Only threads use this placement.
- **On the E-350** (one AP, shared): every thread becomes a task there;
  `HEAVY` is only met through `START_ANYWAY`.

## Walk 3: a thread's life on its core

```mermaid
flowchart LR
    subgraph own["Core of its own"]
        direction TB
        O1["cpu::serve: work ASSIGNED"] --> O2[run_thread]
        O2 --> O3["run_from → ring 3"]
        O3 --> O4["EXIT_THREAD / threads::exit / fault / END_VECTOR<br/>→ usermode::exit → back in run_from"]
        O4 --> O5["ENDED, wake joiner and end_all"]
        O5 --> O6["core IDLE again"]
    end
    subgraph shared["Shared core"]
        direction TB
        S1["serve_shared picks the task"] --> S2["task_start → run_thread"]
        S2 --> S3["run_from → ring 3"]
        S3 -->|"YIELD, rest, wait"| S4["switch_out:<br/>CR3, return ESP, program,<br/>thread, x87 saved"]
        S4 --> S1
        S3 --> S5["ends as on the left"]
        S5 --> S6["task finished → ENDED,<br/>stacks freed by the BSP"]
    end
```

- **Ending a thread is ending a ring 3 flow.** `usermode::exit` jumps back
  to where `enter_user` left the kernel on this core (`return_esp`, per
  core, swapped per task on a shared core). So `EXIT_THREAD` (the system
  call), `threads::exit`, a fault (`end_faulting`) and `END_VECTOR` all end
  exactly the flow that was running: in a thread, that thread; in the
  main thread, the main thread (and then the program, Walk 5).
- **Exit values**: what `EXIT_THREAD`/`threads::exit` passed, 0 for a returning
  function, 128 + the signal for a fault (139 for a page fault),
  137 when it was ended (`ENDED_BY + SIGNAL_KILL`).
- **On a shared core** the scheduler swaps, per task, everything a flow owns
  on that core: [`run_task`](../Src/cpp/kernel/processors/tasks.cpp#L174) and
  [`switch_out`](../Src/cpp/kernel/processors/tasks.cpp#L198) save and restore CR3,
  `usermode::swap_return`, `program::swap_running`, `threads::swap_running`,
  `GS` with its base (64-bit: `FS`'s and `GS`'s bases; `usermode::thread_data`)
  and the x87 and SSE state.

### `self()`: which thread runs here

`cpu::Cpu` keeps `running_thread`, the thread on each core (`running[C]`
below; `nullptr`: a program's first thread, or none).

```mermaid
flowchart TD
    Q(["self() on core C"]) --> R{"running[C]"}
    R -- "a Thread" --> ID[its id]
    R -- nullptr --> MAIN["MAIN (0)"]
    subgraph set["Who sets running[C]"]
        A1["run_thread: swap_running(&thread) before run_from,<br/>back to the old value after"]
        A2["run_task: swap_running(task.thread)"]
        A3["switch_out: task.thread = swap_running(nullptr)"]
    end
```

Only core C writes `running[C]`, so it needs no lock. A task that is not
a thread (a program's first flow on a shared core) saves `nullptr`, and
reads `MAIN`.

### CPU time with one program on several cores

Before threads, `Usage` held one `run_since`: two cores running one program
would overwrite each other's. Now `program.cpp` keeps, per core, which program
it counts (`cpu::Cpu::counted_program`), since when, and the core's halted
cycles then; `Usage` keeps only the sum. `cycles_of` adds the live share of
every core counting that program. The boot processor standing in for a program
(`act_for`, a forwarded call) is not counted, as before.

## Walk 4: waiting (`join`, and the `Waiter`)

The rule: **a task on a shared core never halts for itself** (other tasks
need that core). It gives the core away and is skipped until woken. Only
a core that runs one flow alone halts.

```mermaid
flowchart TD
    W(["tasks::wait(waiter)"]) --> L["cli; take the core's lock"]
    L --> K{woken?}
    K -- yes --> RET([return])
    K -- no --> T{"waiter.task<br/>(set by prepare)"}
    T -- "a task on a shared core" --> B["task state BLOCKED; unlock<br/>switch_out: the scheduler runs the others"]
    B --> SCH{"scheduler: any task READY?"}
    SCH -- yes --> RUNO[runs them]
    SCH -- "no (all blocked or none)" --> H1["halt the shared core<br/>(the scheduler's own halt)"]
    T -- "NONE: alone on its core" --> H2["unlock; cpu::halt()<br/>(sti; hlt; cli)"]
    WK(["tasks::wake(waiter) from any core"]) --> WL["take the waiter's core lock<br/>woken = true<br/>BLOCKED → READY"]
    WL --> IPI["IPI on WAKE_VECTOR to that core"]
    IPI -.ends.-> H1
    IPI -.ends.-> H2
    H1 --> SCH
    RUNO --> SCH
    SCH -- "this task READY again" --> L
    H2 --> L
```

[`prepare`](../Src/cpp/kernel/processors/tasks.cpp#L398),
[`wait`](../Src/cpp/kernel/processors/tasks.cpp#L407),
[`wake`](../Src/cpp/kernel/processors/tasks.cpp#L452).

### Why no wake is lost

The waiting side registers its `Waiter` **under the lock of what it waits
for** and checks the condition there; the waking side changes the
condition and wakes **under the same lock**. `woken` itself is changed
under the waiter's core lock, which `wait` also holds while it decides to
block. So whichever order the two cores take:

```mermaid
sequenceDiagram
    participant J as joiner (core A)
    participant E as ending thread (core B)
    Note over J,E: table lock
    J->>J: lock, thread not ENDED → prepare(waiter), joiner = &waiter, unlock
    E->>E: lock, ENDED, joiner? → wake(waiter), joiner = null, unlock
    Note over E: wake: core A's lock, woken = true,<br/>BLOCKED → READY if blocked, IPI
    J->>J: wait(waiter): core A's lock: woken already → return
    J->>J: lock, ENDED → exit value, free the slot
```

- If the thread ended **before** the joiner took the table lock, the
  joiner sees `ENDED` and never waits.
- If `wake` comes **before** `wait`, `woken` is set and `wait` returns at
  once.
- If `wake` comes **after** `wait` blocked, the task is `BLOCKED` and
  `wake` makes it `READY`, or the core halts and the IPI ends the halt.
- **The waiter lives on the waiting flow's stack.** `wake` copies the
  core and task out of it before setting `woken`, and the waking side
  forgets the pointer (`joiner = nullptr`) under the lock, so nothing
  touches the waiter after the joiner may have left.

### `join` itself

[`join`](../Src/cpp/kernel/processors/threads/threads.cpp#L203):

```mermaid
flowchart TD
    J([join id]) --> C1{"id == MAIN or<br/>id == self()?"}
    C1 -- yes --> NO([false: it would wait for good])
    C1 -- no --> LK[table lock]
    LK --> F{"a slot with this id,<br/>of this program?"}
    F -- no --> NO2([false])
    F -- yes --> O{"another join<br/>waits for it?"}
    O -- yes --> NO3([false])
    O -- no --> E{ENDED?}
    E -- yes --> Y(["exit value; slot FREE; true"])
    E -- no --> IE{program is_ending?}
    IE -- yes --> NO4([false])
    IE -- no --> REG["prepare(waiter); joiner = &waiter; unlock"]
    REG --> WT["tasks::wait(waiter)"]
    WT --> LK
```

## Walk 5: ending

### What ends what

```mermaid
flowchart TD
    E([something ends a flow]) --> WHO{which flow?}
    WHO -- "a side thread:<br/>EXIT_THREAD, threads::exit,<br/>returning, a fault" --> T1["only that thread: ENDED,<br/>the program goes on"]
    WHO -- "the main thread:<br/>EXIT, main returns, a fault" --> M1["run_on_this_core:<br/>threads::end_all, then program::end"]
    WHO -- "a side thread: EXIT" --> X1["programs::end_from_thread:<br/>is_ending = 1, ending_code,<br/>IPI END_VECTOR to the main thread's core"]
    X1 --> M3
    WHO -- "END from another program" --> M2["programs::end: is_ending = 1,<br/>IPI END_VECTOR to the main thread's core"]
    M2 --> M3["the main thread ends<br/>(at once in ring 3, or leaving its call)"]
    M3 --> M1
    M1 --> EA["end_all: every other thread ended,<br/>their slots freed"]
    EA --> PE["program::end (events, ENDED announced),<br/>then the BSP frees the memory"]
```

### `end_all`, and where a thread can be when it is asked to end

[`end_all`](../Src/cpp/kernel/processors/threads/threads.cpp#L416), called from
[`run_on_this_core`](../Src/cpp/kernel/programs/detail/starting.cpp#L63) on the main
thread's core, before `program::end`:

1. Under the table lock: `is_ending = 1` (no thread starts after this:
   `take_slot` checks it under the same lock), every waiting `join` of the
   program is woken (it returns false), and each `RUNNING` thread's core
   gets an IPI on `END_VECTOR`.
2. It waits (`Waiter` in `Program::threads_ended`), woken by each thread's
   end, until no thread of the program is `STARTING` or `RUNNING`.
3. It frees the slots; only then does the program end and its memory go.

Each case of where the thread is at step 1, and what ends it:

```mermaid
flowchart TD
    A(["is_ending = 1, IPI to the thread's core"]) --> W{where is the thread?}
    W -- "ring 3, running" --> R3["END_VECTOR interrupts it:<br/>irq_handler(vector, interrupted), its cs is ring 3<br/>→ end_if_asked → usermode::exit"]
    W -- "in a system call<br/>or module call" --> SC["the IPI sees ring 0: nothing;<br/>syscall_handler / module_call_handler<br/>check end_if_asked on the way out"]
    W -- "waiting in join" --> JN["end_all woke it: join returns false,<br/>then the module call's check on the way out"]
    W -- "waiting in EVENT_WAIT" --> EW["its loop sees is_ending:<br/>returns ERROR, then the check on the way out"]
    W -- "a task on a shared core,<br/>switched out (in YIELD, rest, wait)" --> SW["it is inside a call:<br/>the check on the way out, at its next turn"]
    W -- "handed over, not begun yet" --> NB["run_thread checks is_ending first:<br/>ENDED without entering ring 3"]
    W -- "checked in run_thread just before,<br/>not in ring 3 yet" --> RACE["interrupts are off there; the IPI waits<br/>and arrives right after IRET into ring 3<br/>→ as the first case"]
    W -- "STARTING on the BSP" --> ST["take_slot was before is_ending;<br/>it becomes RUNNING, then 'not begun yet'"]
    R3 --> END([thread ENDED, exit value 137])
    SC --> END
    JN --> END
    EW --> END
    SW --> END
    NB --> END
    RACE --> END
    ST --> NB
```

### The IPI path

```mermaid
sequenceDiagram
    participant M as main thread's core
    participant C as thread's core (ring 3)
    M->>C: apic::send_ipi(apic_id, END_VECTOR)
    C->>C: IRQ_STUBS[0x35] → IRQ_COMMON:<br/>PUSHAD, DS/ES, EAX = vector, EDX = where the CPU pushed EIP, CS, ...
    C->>C: irq_handler(0x35, interrupted): eoi
    C->>C: usermode::end_if_asked(cs):<br/>cs ring 3, a program runs here, its is_ending set
    C->>C: usermode::exit(137): back to run_from<br/>(the IRQ frame is left behind on the kernel stack)
    C->>C: run_thread: ENDED, wake end_all's waiter
    C-->>M: IPI WAKE_VECTOR (tasks::wake)
```

`END_VECTOR` is only meaningful in ring 3 of an ending program: anywhere
else (the kernel, another program, a core idle in `hlt`) it is an EOI and
nothing more, so a late or stray one does no harm. The same IPI is what
makes `END` reach a single-thread program that spins in ring 3, which
before only ended at its next call.

## Walk 6: POSIX threads on top

libpthread (`Src/user/compat/pthread/`, `Output/libpthread.a`: only
programs that start threads link it, `-lpthread` or `Threads::Threads`)
turns the module into `<pthread.h>`. What every program needs stays in
libposix (`Src/user/compat/posix/`): picolibc, rebuilt thread-safe, takes
its locks and `errno` from there, whether the program links libpthread or
not.

```mermaid
flowchart TB
    APP["program: pthread_*, sem_*, malloc, printf, errno"]
    subgraph libpthread
        TH["pthread.cpp<br/>pthread_create / join / exit,<br/>mutex, cond, rwlock, once,<br/>keys, barrier, semaphores"]
    end
    subgraph libposix
        TR["thread_records.cpp<br/>Record per thread,<br/>current(): a thread_local pointer"]
        WT["waiting.cpp<br/>wait_while / wake on a word,<br/>lock / unlock (Drepper)"]
        LL["libc_locks.cpp<br/>__retarget_lock_*,<br/>__lock___libc_recursive_mutex,<br/>__qos_errno"]
    end
    PICO["picolibc<br/>malloc, atexit, environment, FILE"]
    EM["runtime emutls.cpp<br/>thread_local for clang builds<br/>(pthread keys, weakly)"]
    MOD["QKernel module threads<br/>start, exit, join, try_join,<br/>wait_while, wake_waiting,<br/>allocate_stack, release_stack"]
    APP --> TH
    APP --> PICO
    APP --> EM
    PICO --> LL
    EM --> TH
    TH --> TR
    TH --> WT
    LL --> TR
    LL --> WT
    TH --> MOD
    WT --> MOD
```

### Which thread is running: no kernel call

The C library's locks and `pthread_self` need the running thread's
record, so finding it must be cheap. Each thread has a block of thread-local storage that `GS` points at (`FS` in 64-bit programs)
(the runtime's `thread_storage.cpp`), and in it a pointer to its record
(`thread_records.cpp`), which the compiler reads as `gs:[-4]` (through `fs:` in 64-bit programs):

```mermaid
flowchart LR
    Q(["current()"]) --> TL["thread_local Record *<br/>(gs:[offset])"]
    TL --> SET{"set?"}
    SET -- yes --> REC["that thread's Record"]
    SET -- "no (nullptr)" --> MAIN["the main thread's Record"]
```

`errno` needs no record: it is a `thread_local int` of its own in the
same block (`libc_locks.cpp`), and `__qos_errno()` returns its address.

`pthread_create` makes the block at the top of the new thread's stack and
gives its thread pointer to `threads::start`: the thread starts with `GS`
on it. Its first act (`thread_main`) is `thread_records::become` (the
pointer); nothing before that may use the C library's locks.

### A mutex: one word

```mermaid
flowchart TD
    L(["pthread_mutex_lock"]) --> C1{"CAS state 0 → 1"}
    C1 -- succeeded --> HELD([held: no kernel call])
    C1 -- failed --> X["state = 2 (exchange):<br/>someone may wait"]
    X --> W{"was it 0?"}
    W -- yes --> HELD
    W -- no --> K["threads::wait_while(&state, 2)"]
    K --> X
    U(["pthread_mutex_unlock"]) --> X2["exchange state with 0"]
    X2 --> WAS{"was it 2?"}
    WAS -- no --> DONE([free: no kernel call])
    WAS -- yes --> WK["threads::wake_waiting(&state, 1)"]
```

The others follow the same pattern: a condition is a sequence number
that `signal` and `broadcast` change (a waiter waits while it holds the
value it read before letting the mutex go); a read-write lock is a reader
count with a writer bit; once is 0 / 1 running / 2 done; a barrier
counts arrivals and changes a generation word; a semaphore waits while
its value is 0.

### In the kernel: waiting on a word

[`wait_while`](../Src/cpp/kernel/processors/threads/threads.cpp) compares the word **under
the same lock** `wake_waiting` takes (`word_lock`), and registers a
`Waiter` there before letting go, so the usual race (the word changes and
the wake comes between the program's read and its wait) can't lose a
wake: either the compare sees the new value (`CHANGED`), or the waiter is
registered before the wake looks.

```mermaid
sequenceDiagram
    participant A as thread A (lock)
    participant K as kernel (word_lock)
    participant B as thread B (unlock)
    A->>A: exchange(state, 2) gives 1: held by B
    B->>B: exchange(state, 0) gives 2
    A->>K: wait_while(&state, 2)
    K->>K: lock, word is 0 now, not 2
    K-->>A: CHANGED: no wait
    B->>K: wake_waiting(&state, 1): nobody there
    A->>A: exchange(state, 2) gives 0: A holds it
```

Timed waits (`pthread_cond_timedwait`, `sem_timedwait`) pass the time
left in microseconds; `tasks::wait_for` rests for all of it, at most
0.1 s at a time (a core alone naps until the wake's IPI or the rest's end;
a shared core runs its other tasks; a wake ends the rest), and on time-out
takes its slot back under
`word_lock` (if a wake took it first, it counts as woken).

### Starting, ending, reaping

```mermaid
sequenceDiagram
    participant P as pthread_create
    participant K as module threads
    participant T as new thread
    participant J as pthread_join / reaper
    P->>P: calloc Record, threads::allocate_stack (256KB)
    P->>P: thread_table::add (before it runs), its TLS block at the stack's top
    P->>K: threads::start(thread_main, record, stack top, TLS block, placement)
    K-->>P: kernel id (stored atomically in the record)
    K->>T: thread_main(record), GS (64-bit: FS) on its TLS block
    T->>T: result = start(argument)
    T->>T: pthread_exit: key destructors, threads::exit(0)
    J->>K: threads::join (or try_join for a detached one)
    K-->>J: ended: its stack is no longer in use
    J->>J: result from the record, release_stack, free record
```

A detached thread can't free its own stack (it runs on it), and nobody
joins it, so libpthread's reaper does: at every `pthread_create`,
`pthread_join` and `pthread_detach` it `try_join`s the detached records.

## Locks

| Lock | Guards | Taken by |
|---|---|---|
| `threads.cpp` `table_lock` | slot states and ids, `Thread::joiner`, `Program::threads_ended`, `is_ending` against new threads | `take_slot`, `run_thread`'s end, `join`, `end_all` |
| `cpu::Cpu::wait_lock` (one per core) | task states (`READY`, `BLOCKED`, ...), `Waiter::woken` | `tasks::add`, `free_ended`, `wait`, `wake` |
| `threads.cpp` `word_lock` | the word waiters' table; the word's compare in `wait_while` | `wait_while`, `wake_waiting`, `ask_to_end` (after `table_lock`) |
| `program.cpp` `running_lock` | the running program per core, CPU time counting | `run_from`, `swap_running`, `cycles_of`, `limit` |

Order: `table_lock`, then `word_lock`, then a core's lock (`wake` under
either); never the other way round. `wait` holds no lock
while it blocks or halts. Interrupts are off under every lock
(`SpinLock::Hold`).

## Testing

`data/test/threadtest` (`Src/user/threadtest/`, on the test disk, not the
QOS volume): run it from `mods/startup` with a temporary
`programs::run(programs::IfNoFreeCore::WAIT, "data/test/threadtest"sv)`
and `IMG=Output/test.img ./run.sh --headless`, or type it into `sh` (its
main thread is then a task on the shared core). It checks:

| Check | What it exercises |
|---|---|
| two `HEAVY` threads and `main` count to 3,000,000 with atomics | own cores, three cores in one address space |
| they return 0; a joined thread can't be joined again | the first frame, `join` freeing the slot |
| a `LIGHT` thread exits with 42 | a task on a shared core, `threads::exit` |
| x87 state kept across `YIELD`s | the shared core's switches |
| `self()` is `MAIN` in `main`, its id in a `LIGHT` and a `HEAVY` thread | `running[cpu]` and its swap |
| joining itself and `MAIN` refused | `join`'s checks |
| a thread on a shared core starts one beside it and joins it | `BLOCKED` while the other runs on the same core ("no room" when the core is full, as from `sh`) |
| a fault gives 139 | `end_faulting` ending only the thread |
| kernel stacks: 0 bytes and over `MAX_STACK` refused, 48KB used of a 64KB one, an endless recursion on a 16KB one faults (139), released once and not twice, its slot taken again, `MAX_STACKS` and no more, all given back | `allocate_stack`, the never-mapped pages below a stack, `release_stack` |
| unaligned stack, stack outside the program, bad `Work` refused | `place_and_start`'s and the export's checks |
| `HEAVY` + `OFTEN` + `FAIL`: reported, not checked | placement near the caller |
| a thread yielding forever and one spinning in ring 3 at the end | `end_all`, `END_VECTOR`: "exited" must appear |

Passes with 6 processors, with `SMP=8 SMP_TOPOLOGY=sockets=1,cores=4,threads=2`,
and twice in a row from `sh`.

## Limits and what is still open

- **Polling left**: `start`'s `WAIT` (for a free core), `EVENT_WAIT` and
  a forwarded call's wait still rest and look again; they could move onto
  `Waiter`.
- **Not thread-safe yet**: the runtime's own streams
  (`qos::runtime::stream`, `print`: picolibc's stdio is), static locals
  (`-fno-threadsafe-statics`), libstdc++ (`std::thread`, `std::mutex` do
  nothing).
- **Modules with state per program** (`channels`, `fs`, `netsockets`,
  `events`' one mailbox) may now get calls from two cores of one program
  at once.
- **Detaching is libposix's**: the kernel keeps an unjoined thread's slot
  until `try_join` (libpthread's reaper) or the program's end.
- **A shared core holds as many tasks as the kernel heap and the kernel's
  stack area allow** (24KB of stacks a task, `tasks.cpp`, and their guard pages).
- **Visibility**: `ftasklist` shows a program's threads (through
  `threads::info`); `tasklist`, `probed` and the exception line don't yet.
