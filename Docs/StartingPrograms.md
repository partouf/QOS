# System calls on the boot processor, and starting programs

Two parts: how system calls reach the boot processor
(`Src/cpp/kernel/syscalls/forwarded_calls.cpp`), and the calls `RUN` and `STATUS`
on top of that (`Src/cpp/kernel/syscalls/detail/program_calls.cpp`, `run_program.cpp`).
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
2. The AP's handler writes the call into a free call slot: the number and the
   registers (`EBX`, `ECX`, `EDX`; in 64-bit `RDI`, `RSI`, `RDX`, as below). Each thread makes one call at a time;
   16 slots, and a caller that finds none free rests and looks again.
3. The AP wakes the BSP if that one halts (an IPI on `apic::WAKE_VECTOR`, as
   `cpu::run_on` does), looks at the slot for 20 µs and then rests
   (`tasks::rest`) until it says "done". On a shared core the other programs
   run meanwhile.
4. The BSP serves the slots wherever it waits (`serve_until`): while a program
   start at boot waits for a free processor (the running programs' calls may
   be what lets them end), and after the boot for good (`serve_forever`):
   serve every slot that waits, look on for 50 µs after a call, then halt. To
   serve one, it switches to the caller's address space, so the caller's
   pointers can be checked and read as now (`paging::user_readable`). It also
   makes the caller the current program for the call (events, limits and
   channels ask whose call it is). Then it runs the same code as today, writes
   the result into the slot, and switches back.
5. The AP sees "done", puts the result in `EAX` (`RAX`) and returns to the program.

## Which calls stay on the caller's core

| Call | Where | Why |
|---|---|---|
| `EXIT` | caller's core | ends the program running on that core; from a side thread it also asks the main thread's core to |
| `EXIT_THREAD` | caller's core | ends the thread running on that core |
| `YIELD` | caller's core | gives that core to another program, or rests it |
| `EVENT_WAIT` | caller's core | waits; on the BSP it would stop every other call |
| `PROGRAM` | caller's core | only reads which program runs on the core |
| `CLOCK` | caller's core | only reads: after `clock::init()` the clock is `rdtsc` and values that never change, nothing to guard (assumes the cores' TSCs agree) |
| `LINUX_ENTRY` | caller's core | only keeps an address |
| `SET_THREAD_BASE` | caller's core | writes that core's GDT (in 64-bit its `FS` or `GS` base) |
| `INTERRUPT_AT` | caller's core | uses that core's timer |
| `PROTECT_PAGES`, `UNMAP_PAGES` | caller's core | changes the rights of pages that core has in its TLB; refused for a program with threads (no TLB shootdown) |
| `LOOKUP`, `GROW_HEAP`, `MAP_PAGES`, `LIMITS`, `SET_CLOCK`, `TOKEN`, the other `EVENT_*` calls, `DEBUG_*` | BSP | kernel work |
| `RUN` (new) | BSP | loads a program: `qos::programs::start`, which already works only there |
| `COPY_PROGRAM` | BSP, after the caller's core | reads the caller's `GS` and its base on its core (only that core has them), then copies the caller's memory on the BSP (`forwarded_calls::call`), the caller waiting ("Copies of a program") |
| `STATUS` (new) | BSP | reads QKernel's list of programs |
| `END` (new) | BSP | marks programs in QKernel's list; each ends on its own core |

Module calls (`INT 0x81`) aren't system calls: a module's export runs on
the caller's core, unless it hands its work to the boot processor itself.
QKernel's own modules do that (`forwarded_calls::call`) for what only the
boot processor may do, such as changing a program's page tables.

`data/test/bsptest [SECONDS]` shows it: it makes calls of both kinds again and
again and prints how long one takes and how busy CPU 0 is meanwhile. On the
E-350 (2026-12-16) one that goes to the boot processor takes 3.2 to 3.6 µs and
keeps CPU 0 99.8% busy; `PROGRAM` takes 0.6 µs, `CLOCK` 0.8 µs, and CPU 0 sleeps.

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
	std::uint32_t clearance;    // the clearance it runs in: CALLERS_CLEARANCE, or one of less privilege (a higher number; else INVALID)
	std::uint32_t terminal; // CALLERS_STREAMS, or the terminal (0-7) the streams named by no file lead to: clearances 0 to 2 only (else INVALID)
};
enum class Result : std::uint32_t {
	STARTED, INVALID, NO_FILE, NOT_EXECUTABLE, NOT_A_PROGRAM, ARGUMENTS_TOO_BIG,
	READ_FAILED, NO_LIBRARY, UNRESOLVED_IMPORT, NO_CORE, LIST_FULL, NO_MEMORY, STREAMS,
	NOT_FOR_QOS, OTHER_SYSTEM_CALLS,	// the program's note (qos/abi/program_note.h)
		LINUX_PROGRAM, OTHER_PROCESSOR,	// what it is instead (qos/kernel/program_identity.h)
	OVER_LIMIT,	// COPY_PROGRAM only

};

// STATUS: EBX = program number, ECX = pointer to a uint32 for the exit
// code -> EAX = a Status: RUNNING, ENDED (exit code written) or NO_PROGRAM.
// Answers at once: there is no waiting in the kernel. The exit code belongs
// to the program's entry in QKernel's list and is there as long as the
// entry is: once the entry is reused for a new program (the oldest
// finished first, before the list grows), the number is NO_PROGRAM.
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
`RUN` returns `NO_CORE`.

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

`RUN` tries once: either the program has started (`STARTED`, its
number written through `ECX`), or an error code comes back at once. The program or its library
decides what to do with an error (try again later, report it); the kernel
neither retries nor waits for a free processor.

Waiting is the caller's own: it asks `STATUS` again, resting in between
(`YIELD` with a time).

## Whose program it is

QKernel keeps a uid, a gid and further groups for every program
(`qos/kernel/users.h`): only numbers, their names and accounts are the module
`userenv`'s. The user's choice (2026-12-30): given when a program is
started, never changed while it runs (no `setuid` that changes anything).

- What the kernel or a module starts is 0, 0, without further groups.
- What a program starts has its starter's user, a copy (`fork`) its
  original's, threads their program's.
- A program of clearances 0 to 2 (later: `login`) starts one as another user:
  the flag `run::AS_USER`, with which `RUN`'s request is a `run::UserRequest`
  (`qos::runtime::run_as`); from any other clearance `INVALID`. It says nothing
  about the clearance, which the request gives apart from it.
- `programs::user(program, ...)` tells it, for any running program, to modules
  and programs (`qos::runtime::user`, libposix's `getuid`, `getgid`,
  `getgroups`, Linux's through `bin/linux`, `id` in `sh`). Programs import it
  weakly: on a QKernel without it they run and see 0.

It doesn't decide yet which files a program may open or change: the clearance
does. The test: `data/test/runtest`.

## Ending a program

`END` (`EBX` = a program's number, answer a `qos::run::EndResult`; in programs
`qos::runtime::end(number)`, libposix's `kill(pid, signal)`): allowed for a
program that started it, or started one of the programs it was started from
(`Program::parent`, as far as those still run), and for a privileged program
(clearances 0 to 2: the system, modules, the daemons that `startup` starts) when
the program runs with the caller's clearance or a less privileged one; else
`NOT_ALLOWED` (`detail::may_end`, `Src/cpp/kernel/programs/detail/program_table.cpp`).
A program's clearance is its starter's (or less privileged), never its file's, so
everything `sh` starts runs with clearance 4 and can end only what it started: a
program that hangs is ended through a daemon: `sudo kill NUMBER`
(`Docs/Sudo.md`) or `sbin/probed` (`qos.kill(number)`, `tools/probe.py HOST --end NUMBER`, the number as
`tasklist` shows it). A program waiting inside a module call (`sh` reading
the keyboard) ends when that call returns;
`NO_PROGRAM` if none runs with that number. On the boot processor it marks the
program and every running program started from it, at any depth
(`Program::is_ending`, `qos::programs::end`), and answers `ENDING` at once.
Each marked program ends on its own core, at once in ring 3 (an IPI on
`apic::END_VECTOR`), else on its way out of the call it is in
(`usermode::end_if_asked`, only for calls from ring 3), as a program killed by
a signal: exit code `ENDED_BY + 9` (137). So a loop that never calls the
kernel ends too. `sbin/sshd` uses it to end what runs for a client that
went away.

The same rule decides who may change a program's limits (`LIMITS`,
`qos::programs::may_act_on`): the program itself and whoever may end it; reading
them is open to every program.

## What runs: commands and origins

`programs::info(index)` lists the programs (`programs::places()` places
now: the list grows as more programs run or wait to be freed at once; an
ended one keeps its place until it is needed), `programs::origin(number)` says
what one is: its command (path and arguments, at most 128 characters,
printable), the program that started it, and whether it is a copy that still
runs the same (`fork`); `programs::processors(number)` which processors its threads ran on. They are open to every program, so an argument is no
place for a password. `programs::set_command` changes the caller's own:
`bin/linux` does at each `exec`.

`bin/ftasklist` (terminal 7, Alt+F8) draws them as a tree, ended
ones for 10 seconds more with their exit code; `bin/tasklist` as a list.

## Copies of a program

`COPY_PROGRAM` (`qos/abi/syscall.h`; `qos::programs::start_copy`,
`qos::program::copy`) starts a copy of its caller: what `fork` is made of.
Programs use `qos::runtime::copy` (`qos/runtime/programs.h`) or libposix's
`fork`.

The call takes an address and a stack pointer, and the copy starts there
with the registers of any program's start, except `GS` and its base: the
caller's, so its thread-local storage (`Docs/Threads.md`, "Native TLS"), at
the same address in the copy's memory, is there from the copy's first
instruction. What else has to survive, the runtime keeps on the stack
(`Src/user/runtime/copy_program.cpp`: the registers a function must keep,
the x87 and SSE).

| In the copy | |
|---|---|
| its memory | every page copied at once (no copy-on-write), with the same rights; libraries' code stays shared, one user more |
| its limits, clearance, heap, `LINUX_ENTRY` | as the original's |
| standard streams | the same, with one position (`channels::inherit`) |
| mounts of `fs` | the same points; `/tmp` has the same files for both, until the last of them ends (`fs::inherit`); `/proc/self` is the copy's own |
| ends of streams the original holds (`fs::hold`) | held by the copy too, one more of each (`fs::inherit`), given back when it ends |
| environment, working directory | the original's group (`userenv::join`) |
| CPU time | from 0 |
| `GS` and its base | the caller's |
| **not there** | the other threads (only the calling one goes on in the copy, as with POSIX's `fork`), sockets, event subscriptions |

It runs on a shared core if `sharing` allows one, else on its own.

Checked before anything is copied (`qos/abi/limits.h`):

- `PROGRAMS` (`RLIMIT_NPROC`, 64, at most 256): how many programs of one
  family may run, the family being all that descend from the same first
  one, through `RUN` or copies. Else `OVER_LIMIT`. Only copying is checked;
  `RUN` isn't.
- `DATA` and `ADDRESS_SPACE`: the caller's heap and all its pages, against
  its limits as they are now (it may have lowered them since). Else
  `NO_MEMORY`, as when there aren't that many free frames.

In QEMU (KVM) a small program's `fork` takes about 0.9 ms, one with 8MB of
heap 2.7 ms, and it is waited for about 1 ms later. On the E-350 a small program's
`fork` takes 1.3 ms (2026-12-16).

libposix (`Src/user/compat/posix/process/fork.cpp`): `fork`. Open files come along
in the copy's memory, each with a position of its own from then on. Pipes
connect the two, as on Linux: before the copy is made every pipe becomes a
stream of `fs` (as for `posix_spawn`, below) and the ends the original has
are held in `fs` (`fs::hold`, counted as ends of the stream), which the copy
then holds too. Closing an end gives it back (`fs::let_go`), and so does the
end of the program, however it ends (a fault too): the reader gets the end,
the writer `EPIPE`. `fork` is `EAGAIN` if `fs` has no room for a stream
(`fs::MOST_STREAMS`, 32 in the system) or a hold (`fs::MOST_HOLDS`, 64);
each pipe open at a fork takes a stream until both its sides are gone. ELinks'
lookups (a copy answering through a pipe) and BusyBox's `sh` pipelines work
so. `data/test/forktest` tests `fork` (the same file runs on Linux
and with `bin/linux`), `data/test/copytest` the limits and what is QOS's own.

Waiting (`children.cpp`): `waitpid`, `wait` and `wait3` ask `STATUS`, for the
programs started with `fork` and with `posix_spawn`. No `SIGCHLD`.

## `posix_spawn`

libposix's `posix_spawn` and `posix_spawnp` (`Src/user/compat/posix/process/spawn.cpp`)
are `RUN`, on a shared core if one will take it. The file actions (`addopen`,
`adddup2`, `addclose`, `addchdir`) are worked out in the caller first, then
each standard stream of the new program is one of these:

| Stream | How |
|---|---|
| the caller's, at the same number or the same terminal | `RUN`'s default |
| a file, from its start; output also at its end | its path (`APPEND`) |
| `/dev/null`, or a closed descriptor | `channels::NULL_DEVICE` |
| a pipe's end | the pipe becomes a stream of `fs` (`Docs/FsLayers.md`), with what was in it (`pipes.cpp`: `share`) |
| a pipe's reading end that can only read its end (never shared, its writing end closed, empty) | `channels::NULL_DEVICE`, not shared (`pipes::is_finished`): GNU Make gives every job but one such a pipe as its input; shared, its stream's name would go after the first job, and the next one couldn't start |

- **Pipes:** the caller keeps reading and writing its own ends as before, now
  through `fs`, and waits (or `EAGAIN` with `O_NONBLOCK`); `poll` works on
  them. The end of the file and `SIGPIPE` come as on Linux, once the last end
  on the other side is closed or its program ended. At most 32 shared pipes in
  the whole system (`fs::MOST_STREAMS`), then `EAGAIN`.
- **Environment and working directory:** the new program's own, as POSIX has
  it: the `envp` given, the caller's directory or `addchdir`'s, in an
  environment group made for it (`userenv::offer`). What it changes doesn't
  reach the caller, unlike after `RUN` alone.
- **Refused with `ENOTSUP`,** before anything starts: a file action that
  leaves a descriptor from 3 on; files in `/tmp` (each program has its own);
  one file for both `stdout` and `stderr` (`RUN` gives each a position of its
  own: they would write over each other; a pipe for both works); the caller's
  `stdout` as `stderr` if they lead to different places and it is no terminal;
  other devices and sockets; another process group, scheduling.
- **Different without an error:** descriptors from 3 on that are just open
  don't go along; `argv[0]` is always the path.

`data/test/spawntest` tests it (the same file on Linux).
