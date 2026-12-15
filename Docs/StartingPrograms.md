# System calls on the boot processor, and starting programs

Two parts: how system calls reach the boot processor
(`Src/cpp/kernel/forwarded_calls.cpp`), and the calls `RUN` and `STATUS`
on top of that (`Src/cpp/kernel/syscall.cpp`, `run_program.cpp`).
Tested by `data/test/runtest` (`Docs/UserPrograms.md`).

## The rule

All system calls are carried out on the boot processor (BSP), unless a
call has a good reason to run on the caller's own core. The kernel's work
(loading programs, memory, paging) happens on the BSP; programs run on the
other processors (APs).

Before this every system call ran on the caller's AP, and after the boot
the BSP only halted.

## How a call reaches the BSP

1. The program executes `INT 0x80` on its AP, as now.
2. The AP's handler writes the call into the program's call slot: the
   number and the registers (`EBX`, `ECX`, `EDX`, ...). Each program
   makes one call at a time; 16 slots, as many as programs can run.
3. The AP wakes the BSP (an IPI on `apic::WAKE_VECTOR`, as `cpu::run_on`
   does) and rests (`tasks::rest`) until the slot says "done". On a shared
   core the other programs run meanwhile.
4. The BSP serves the slots wherever it waits (`serve_until`): while a
   program start at boot waits for a free processor (the running
   programs' calls may be what lets them end), and after the boot for good
   (`serve_forever`): halt, then serve every slot that waits.
   To serve one, it switches to the caller's address space, so the
   caller's pointers can be checked and read as now
   (`paging::user_readable`). It also makes the caller the current program
   for the call (events, limits and channels ask whose call it is). Then
   it runs the same code as today, writes the result into the slot, and
   switches back.
5. The AP sees "done", puts the result in `EAX` and returns to the program.

## Which calls stay on the caller's core

| Call | Where | Why |
|---|---|---|
| `EXIT` | caller's core | ends the program running on that core |
| `YIELD` | caller's core | gives that core to another program, or rests it |
| `EVENT_WAIT` | caller's core | waits; on the BSP it would stop every other call |
| `PROGRAM` | caller's core | only reads which program runs on the core |
| `CLOCK` | caller's core | only reads: after `clock::init()` the clock is `rdtsc` and values that never change, nothing to guard (assumes the cores' TSCs agree) |
| `LINUX_ENTRY` | caller's core | only keeps an address |
| `SET_THREAD_BASE` | caller's core | writes that core's GDT |
| `PROTECT_PAGES`, `UNMAP_PAGES` | caller's core | changes the rights of pages that core has in its TLB; refused for a program with threads (no TLB shootdown) |
| `LOOKUP`, `GROW_HEAP`, `MAP_PAGES`, `LIMITS`, the other `EVENT_*` calls, `DEBUG_*` | BSP | kernel work |
| `RUN` (new) | BSP | loads a program: today's `qos::programs::run`, which already works only there |
| `STATUS` (new) | BSP | reads QKernel's list of programs |
| `END` (new) | BSP | marks programs in QKernel's list; each ends on its own core |

Module calls (`INT 0x81`) aren't system calls and don't change: a module's
export runs on the caller's core.

## The new calls

`qos/abi/run.h` (namespace `qos::run`); in programs `qos/runtime/programs.h`:

```cpp
// RUN: EBX = pointer to a Request (read only), ECX = pointer to a uint32
// for the new program's number -> EAX = a Result: STARTED once the program
// has started (its number written there), or at once why not (nothing
// written). Carried out on the BSP by qos::programs::start. The number and
// the result are separate, so program numbers keep their whole range.
struct Request {
	const char *path;       std::uint32_t path_length;       // "bin/ls"
	const char *arguments;  std::uint32_t arguments_length;  // "-l\0etc\0"
	const char *in;         std::uint32_t in_length;         // a file, or empty: as the caller's
	const char *out;        std::uint32_t out_length;
	const char *err;        std::uint32_t err_length;
	Sharing sharing;        // OWN_CORE, ALLOWED, ONLY: where it may run, always given
	std::uint32_t flags;    // APPEND (for out and err named here)
	std::uint32_t group;    // the group it runs in: CALLERS_GROUP, or one of less privilege (a higher number; else INVALID)
	std::uint32_t terminal; // CALLERS_STREAMS, or the terminal (0-7) the streams named by no file lead to: groups 0 to 2 only (else INVALID)
};
enum class Result : std::uint32_t {
	STARTED, INVALID, NO_FILE, NOT_EXECUTABLE, NOT_A_PROGRAM, ARGUMENTS_TOO_BIG,
	READ_FAILED, NO_LIBRARY, UNRESOLVED_IMPORT, NO_CORE, LIST_FULL, NO_MEMORY, STREAMS,
	NOT_FOR_QOS, OTHER_SYSTEM_CALLS,	// the program's note (qos/abi/program_note.h)
	LINUX_PROGRAM, OTHER_PROCESSOR,	// what it is instead (qos/kernel/program_identity.h)
};

// STATUS: EBX = program number, ECX = pointer to a uint32 for the exit
// code -> EAX = a Status: RUNNING, ENDED (exit code written) or NO_PROGRAM.
// Answers at once: there is no waiting in the kernel. The exit code belongs
// to the program's entry in QKernel's list and is there as long as the
// entry is: once the entry is reused for a new program (16 places, the
// oldest finished first), the number is NO_PROGRAM.
enum class Status : std::uint32_t { RUNNING, ENDED, NO_PROGRAM };
```

```cpp
const auto started = qos::runtime::run("bin/ls"sv, {"etc"sv}, qos::run::Sharing::ALLOWED, {.out = "etc/ls.txt"sv});
if (!started) { qos::runtime::describe(started.error()); ... }
while (qos::runtime::status(*started).status == qos::run::Status::RUNNING) {
	qos::runtime::rest(10000);
}
```

Where and how the child runs is always the caller's to say (`sharing`),
as with the kernel's `qos::programs::run`; it doesn't follow the caller,
whose core may not take another program at all. If no processor fits,
`RUN` returns `RUN_NO_CORE`.

What the child takes from the caller:

- **Its resource limits** (`LIMITS`, `qos/abi/limits.h`): the child starts
  with a copy of the caller's limits as they are at `RUN`, and changes its
  own afterwards without touching the caller's.
- **Its standard streams:** each of `IN`, `OUT` and `ERR` leads where the
  caller's does (the same terminal, or the same file), unless the request
  names a file for it. A file stream is the same stream: caller and child
  share one position in the file (`channels` keeps the offset in the
  connection; the child's connection uses the caller's), so their output
  follows each other instead of overwriting.

`RUN` tries once: either the program has started (`RUN_STARTED`, its
number written through `ECX`), or an error code comes back at once. The program or its library
decides what to do with an error (try again later, report it); the kernel
neither retries nor waits for a free processor.

Waiting is the caller's own: it asks `STATUS` again, resting in between
(`YIELD` with a time).

## Ending a program

`END` (`EBX` = a program's number, answer a `qos::run::EndResult`; in
programs `qos::runtime::end(number)`, libposix's `kill(pid, signal)`):
allowed for a program that started it, or started one of the programs it
was started from (`Program::parent`, as far as those still run), else
`NOT_ALLOWED`; `NO_PROGRAM` if none runs with that number. On the boot
processor it marks the program and every running program started from it,
at any depth (`Program::is_ending`, `qos::programs::end`), and answers
`ENDING` at once. Each marked program ends on its own core at its next
system call or module call (`usermode::end_if_asked`, only for calls from
ring 3), as a program killed by a signal: exit code `ENDED_BY + 9` (137).
A program that never calls the kernel (a loop of its own) isn't reached:
programs aren't interrupted, and a shared core switches only when a
program gives it away. `sbin/sshd` uses it to end a command whose client went
away, or that ran longer than 10 minutes.

