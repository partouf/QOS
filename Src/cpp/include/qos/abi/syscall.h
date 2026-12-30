#pragma once

// System calls (QKernel): INT 0x80, entry code in Src/include/syscall.inc;
// in the 64-bit image also the SYSCALL instruction, which only Linux
// programs use (LINUX_ENTRY).
//
// Convention (as in Linux): EAX = number, EBX, ECX, EDX = arguments 0, 1,
// 2, EAX = result; in 64-bit programs RAX = number, RDI, RSI, RDX =
// arguments (as a System V call has them, Docs/LongMode.md), RAX = result.
// Unknown numbers return ERROR (0xFFFFFFFF; in RAX zero-extended, not -1).
// The numbers are QOS's own, from FIRST on (not Linux's: those below FIRST
// go to the program's LINUX_ENTRY). Programs call them through the
// wrappers of qos/runtime/ (qos::runtime::system_call underneath).
//
// Where they are carried out: on the boot processor, which does the
// kernel's work (the call is handed over from the program's processor,
// which rests until the answer comes: Src/cpp/kernel/syscalls/forwarded_calls.cpp),
// except the calls that act on the caller's own core or only read
// (stays_on_caller in Src/cpp/kernel/syscalls/syscall.cpp); each call's
// "Runs on" says which. Docs/StartingPrograms.md.
//
// Each call is described above its number in Number below, in a fixed
// form that tools/make_api_docs.py reads for the documentation site:
//
//   // NAME: what it does, one sentence.
//   //   EBX (RDI): the first argument      (one line per argument it takes)
//   //   -> the result, and ERROR (or which other values) when
//   //   Runs on: the caller's core | the boot processor
//   //   See: the wrappers programs call, the document that explains it
//   //   further lines: behaviour worth knowing (waiting, limits, who may)
//
// A line indented two more spaces continues the line above it.
//
// Pointers from programs are checked with paging::user_readable or
// user_writable (the range lies in the caller's user pages) before the
// kernel reads or writes them, and what is read is copied first. Debug
// calls have a range of their own (DEBUG_FIRST) and are not part of the
// interface programs are meant to use.

#include "qos/qos.h"

#include <cstdint>

namespace qos::syscall {

constexpr std::uint8_t VECTOR = 0x80;

// QOS's numbers start here. Below lie Linux's (i386 and x86_64), kept
// free so that the number says whose call an INT 0x80 (or a SYSCALL) is:
// they go to the program's LINUX_ENTRY; without one they are unknown
// numbers.
constexpr std::uint32_t FIRST = 0x10000;

// The version of the system calls, which every program carries in its note
// (qos/abi/program_note.h); QKernel refuses the others. One higher when a
// call changes so that programs built before no longer work (a new call
// doesn't); Src/user/user.ld has the same number.
constexpr std::uint32_t VERSION = 1;

enum Number : std::uint32_t {
	// EXIT: end the program with an exit code, from whichever of its threads calls it.
	//   EBX (RDI): the exit code (0: success; the low 32 bits)
	//   -> doesn't return: the core's qos::usermode::run() returns the code; ERROR when no program
	//     runs (called by the kernel itself)
	//   Runs on: the caller's core
	//   See: qos/runtime/program.h (qos::runtime::exit, through the C library's exit and libposix's
	//     _exit, which flushes the streams first); Docs/Kernel.md
	//   Every other thread ends with it, as with END: at once in ring 3, else on its way out of
	//     the call it is in. The first code counts if several threads call it. EXIT_THREAD ends
	//     only the caller.
	EXIT = FIRST,
	// LOOKUP: find a module export by its Itanium-mangled name and give its Id, which a program
	// calls through INT 0x81 or its trampoline.
	//   EBX (RDI): pointer to the name ("_ZN7testmod3addEjj"), copied before it is used
	//   ECX (RSI): the name's length in bytes, at most qos::symbols::MAX_MANGLED_NAME (166)
	//   -> the export's Id (its trampoline: trampoline_address(Id)); ERROR if there is no such
	//     export, it is MODULES_ONLY, the name is longer or not in the caller's memory
	//   Runs on: the boot processor
	//   See: qos/runtime/module_call.h (qos::runtime::lookup_export, qos::runtime::call);
	//     Docs/Modules.md
	//   Programs usually don't need it: the loader binds a program's imports of module exports to
	//     their trampolines (qos/kernel/symbols.h).
	LOOKUP = FIRST + 1,
	// GROW_HEAP: map new zeroed, writable pages at the end of the program's heap.
	//   EBX (RDI): how many pages (4KB each); 0: only ask where the heap ends
	//   -> the address of the first new page (with 0 pages: the current end); ERROR if no program
	//     runs, the heap would pass its area or the program's limit DATA (qos/abi/limits.h), or
	//     there aren't that many free frames (then nothing of the call stays mapped)
	//   Runs on: the boot processor
	//   See: qos/runtime/heap.h (qos::runtime::grow_heap; libposix's sbrk, under malloc);
	//     Docs/Kernel.md (Programs: Heap)
	//   Consecutive calls give consecutive pages. A request for more pages than there are free
	//     frames is refused before anything is mapped. There is no shrinking: the pages are the
	//     program's until it ends.
	GROW_HEAP = FIRST + 2,
	// EVENT_CREATE: make a new event topic, owned by the calling program.
	//   EBX (RDI): pointer to the topic's name ("demo.ticks")
	//   ECX (RSI): the name's length, 1 to 24 (events::MAX_TOPIC_NAME)
	//   EDX (RDX): flags: 0 or events::MERGE (equal events merge in a mailbox)
	//   -> the new topic's Id; ERROR if no program runs, another flag is given, the name isn't in
	//     the caller's memory, is empty, longer than 24 characters or taken, or the topic table
	//     is full
	//   Runs on: the boot processor
	//   See: qos/runtime/events.h (qos::runtime::Topic::create); qos/modules/events.h;
	//     Docs/Kernel.md (Events)
	//   Only the owner may publish on it; it goes, CLOSED to its subscribers, when the program
	//     ends.
	EVENT_CREATE = FIRST + 3,
	// EVENT_FIND: find an event topic by its name.
	//   EBX (RDI): pointer to the name
	//   ECX (RSI): the name's length, at most 24
	//   -> the topic's Id; ERROR if no program runs, the name isn't in the caller's memory or is
	//     too long, there is no such topic, or it is MODULES_ONLY (closed to programs)
	//   Runs on: the boot processor
	//   See: qos/runtime/events.h (qos::runtime::Topic::find); Docs/Kernel.md (Events)
	EVENT_FIND = FIRST + 4,
	// EVENT_SUBSCRIBE: subscribe the program's mailbox to a topic's events, all or those with one
	// key.
	//   EBX (RDI): the topic (EVENT_CREATE's or EVENT_FIND's)
	//   ECX (RSI): the key to receive (events::ANY: every key)
	//   -> a subscription; ERROR if no program runs, the mailbox table is full (the program's
	//     mailbox is made here the first time), the topic is unknown or MODULES_ONLY, it is
	//     OWN_TERMINAL and the key no terminal a stream of the program leads to, or the
	//     subscription table is full
	//   Runs on: the boot processor
	//   See: qos/runtime/events.h (Topic::subscribe); Docs/Kernel.md (Events)
	//   Subscribing twice gives two subscriptions (and each event twice).
	EVENT_SUBSCRIBE = FIRST + 5,
	// EVENT_UNSUBSCRIBE: end one of the program's subscriptions.
	//   EBX (RDI): the subscription (EVENT_SUBSCRIBE's)
	//   -> 0; ERROR if no program runs, it has no mailbox, or the subscription isn't one of its
	//     own
	//   Runs on: the boot processor
	//   See: qos/runtime/events.h (Topic::unsubscribe, also by Topic's destructor);
	//     Docs/Kernel.md (Events)
	EVENT_UNSUBSCRIBE = FIRST + 6,
	// EVENT_PUBLISH: put an event into the mailbox of every subscriber of its topic.
	//   EBX (RDI): pointer to an events::Event (32 bytes: topic, kind, key, sequence, data[2];
	//     qos/modules/events.h), copied first; its sequence is ignored, the kernel sets it
	//   -> 0; ERROR if no program runs, the event isn't in the caller's memory, the topic is
	//     unknown or not the program's own, or the kind is reserved (events::KIND_RESERVED and up)
	//   Runs on: the boot processor
	//   See: qos/runtime/events.h (Topic::publish); Docs/Kernel.md (Events)
	//   Publish after the action: subscribers may act on the event at once.
	EVENT_PUBLISH = FIRST + 7,
	// EVENT_RECEIVE: take the oldest event out of the program's mailbox.
	//   EBX (RDI): pointer to 32 bytes for an events::Event
	//   -> 0 and the event written there; ERROR if no program runs, it has no mailbox (subscribe
	//     first), the pointer isn't writable memory of the caller's (checked before anything is
	//     taken out), or no event waits
	//   Runs on: the boot processor
	//   See: qos/runtime/events.h (qos::runtime::Mailbox::receive); Docs/Kernel.md (Events)
	//   Answers at once; EVENT_WAIT waits for one. An event of kind events::LOST says how many
	//     were dropped (data[0]); events::CLOSED that a topic is gone.
	EVENT_RECEIVE = FIRST + 8,
	// EVENT_WAIT: wait until an event waits in the program's mailbox, or a timeout.
	//   EBX (RDI): the timeout in timer ticks (100 per second); 0: none
	//   -> 0 once an event waits (at once if one does; it stays there: EVENT_RECEIVE takes it);
	//     ERROR on the timeout, without a mailbox (subscribe first), when no program runs, or
	//     when the program is being ended (END)
	//   Runs on: the caller's core
	//   See: qos/runtime/events.h (qos::runtime::Mailbox::wait); Docs/Kernel.md (Events),
	//     Docs/Cooperative.md
	//   Waits by resting 200 microseconds at a time (tasks::rest), with interrupts allowed: on a
	//     shared core the other programs run meanwhile, a core of its own naps. Without a timer
	//     (no APIC) the timeout never comes.
	EVENT_WAIT = FIRST + 9,
	// LIMITS: read, and optionally set, one resource limit of the caller or of another running
	// program (prlimit).
	//   EBX (RDI): pointer to a qos::limits::Request (qos/abi/limits.h, 48 bytes): program (0:
	//     the caller), resource, has_new_limit, new_limit; old_limit is written back
	//   -> a qos::limits::Result: OK (the limit before in old_limit; with has_new_limit set to
	//     new_limit), BAD_RESOURCE, BAD_LIMIT (current above maximum), NOT_ALLOWED (a maximum
	//     raised, or another program's limit the caller may not change), NO_SUCH_PROGRAM,
	//     BAD_REQUEST (the request isn't writable memory of the caller's); never ERROR
	//   Runs on: the boot processor
	//   See: libposix's prlimit, getrlimit, setrlimit (Src/user/compat/posix/process/resource.cpp);
	//     Docs/Kernel.md
	//   Enforced are DATA (GROW_HEAP), STACK (at load), and for COPY_PROGRAM and threads PROGRAMS,
	//     ADDRESS_SPACE and THREADS; the others are only kept and reported. No program may raise a
	//     maximum. Reading is open to every program; changing only the caller's own limits, those
	//     of a program it started (or one started from that), or as a daemon (clearances 0-2) those of
	//     a program of its clearance or a less privileged one: END's rule.
	LIMITS = FIRST + 10,
	// CLOCK: read one of QKernel's clocks, in nanoseconds.
	//   EBX (RDI): which: UTC_CLOCK (since 1970-01-01 UTC, POSIX time) or MONOTONIC_CLOCK (since
	//     QKernel started, never jumps)
	//   ECX (RSI): pointer to a std::int64_t for the time
	//   -> 0 and the time written there; ERROR for another clock, or a pointer that isn't
	//     writable memory of the caller's
	//   Runs on: the caller's core
	//   See: qos/runtime/clock.h (qos::runtime::clock::utc, monotonic; libposix's clock_gettime,
	//     gettimeofday, time); Docs/Kernel.md (Time)
	//   Without a TSC both step by the timer's 10 ms.
	CLOCK = FIRST + 11,
	// PROGRAM: the calling program's number.
	//   -> its number (1, 2, ... in start order, never reused: qos/modules/programs.h); ERROR when
	//     no program runs (called by the kernel itself)
	//   Runs on: the caller's core
	//   See: qos/runtime/program.h (qos::runtime::program_number; libposix's getpid);
	//     Docs/Kernel.md
	PROGRAM = FIRST + 12,
	// YIELD: give the core away, to the next program on a shared core or for a rest of about a
	// given time.
	//   EBX (RDI): microseconds: 0 to only let the next program on a shared core run; more to
	//     rest about that long (at most 0.1 s)
	//   -> 0, once the caller runs again
	//   Runs on: the caller's core
	//   See: qos/runtime/programs.h (qos::runtime::rest; libposix's sched_yield, nanosleep, poll's
	//     waiting); Docs/Cooperative.md
	//   With 0 on a core that isn't shared (or has no other program) it returns at once. With a
	//     time on a shared core the other programs run meanwhile (the core naps when all rest);
	//     on a core of its own the core naps, woken sooner by any interrupt. QOS is cooperative:
	//     a program that never yields or waits keeps its core.
	YIELD = FIRST + 13,
	// RUN: start a program, as the request says, and say at once whether it started.
	//   EBX (RDI): pointer to a qos::run::Request (qos/abi/run.h): path, arguments (each followed
	//     by a '\0', at most run::MAX_ARGUMENTS bytes), a file for each standard stream or none
	//     (then the caller's), sharing, flags (APPEND, AS_USER), clearance, terminal; with AS_USER a
	//     qos::run::UserRequest (uid, gid, further groups); copied before it is used
	//   ECX (RSI): pointer to a uint32 for the new program's number
	//   -> a qos::run::Result: STARTED (the number written through ECX), else why not (nothing
	//     written): INVALID (a pointer outside the caller, an unknown sharing or flag, a clearance of
	//     more privilege than the caller's, a terminal not the caller's to use, AS_USER from
	//     a clearance above 2), NO_FILE,
	//     NOT_EXECUTABLE, NOT_A_PROGRAM, ARGUMENTS_TOO_BIG, NO_LIBRARY, UNRESOLVED_IMPORT,
	//     NO_CORE, NO_MEMORY, STREAMS, OTHER_SYSTEM_CALLS, LINUX_PROGRAM, ...; never ERROR
	//   Runs on: the boot processor
	//   See: qos/runtime/programs.h (qos::runtime::run); Docs/StartingPrograms.md
	//   Tries once: no retrying, no waiting for a free core (NO_CORE: the caller decides). The new
	//     program takes the caller's resource limits, its user (uid, gid, groups) unless AS_USER
	//     gives another, its clearance unless a less privileged one is asked, and for each stream the request names no file for, the caller's (the same
	//     terminal, or the same file at one shared position). A terminal 0-7 only for programs
	//     of clearances 0 to 2; any program may name a remote terminal it made (channels).
	RUN = FIRST + 14,
	// STATUS: how a program is: running, ended (with its exit code) or unknown.
	//   EBX (RDI): the program's number (RUN's or COPY_PROGRAM's)
	//   ECX (RSI): pointer to a uint32 for its exit code
	//   -> a qos::run::Status: RUNNING, ENDED (the exit code written through ECX) or NO_PROGRAM
	//     (never started, or its place in QKernel's list was reused); ERROR if the pointer isn't
	//     writable memory of the caller's
	//   Runs on: the boot processor
	//   See: qos/runtime/programs.h (qos::runtime::status; libposix's waitpid);
	//     Docs/StartingPrograms.md
	//   Answers at once: waiting is the caller's (ask again, YIELD in between). Any program may ask
	//     about any number.
	STATUS = FIRST + 15,
	// END: end a program, and every program started from it, as if killed.
	//   EBX (RDI): the program's number
	//   -> a qos::run::EndResult: ENDING (asked to end), NO_PROGRAM (none runs with that number)
	//     or NOT_ALLOWED; never ERROR
	//   Runs on: the boot processor
	//   See: qos/runtime/programs.h (qos::runtime::end; libposix's kill); Docs/StartingPrograms.md
	//     ("Ending a program")
	//   Allowed if the caller started it (or one of the programs it was started from), or the
	//     caller runs with clearances 0 to 2 (the daemons) and the program in the caller's clearance or a
	//     less privileged one. Each ends with exit code 128 + 9: in ring 3 at once (an IPI to its
	//     core), in a system call or module call on its way out of it; its threads with it.
	//     Answers at once: STATUS says when it has ended.
	END = FIRST + 16,
	// SET_CLOCK: set the UTC clock, and the RTC, to a time.
	//   EBX (RDI): pointer to a std::int64_t: nanoseconds since 1970-01-01 UTC
	//   -> 0: set, also in the RTC; RTC_NOT_SET: the clock is set but the RTC couldn't take it;
	//     NOT_ALLOWED for a program of a clearance above programs::CLEARANCE_DAEMONS (2); ERROR for a
	//     negative time or a pointer outside the caller's memory
	//   Runs on: the boot processor
	//   See: libposix's clock_settime, settimeofday (Src/user/compat/posix/time.cpp; sbin/ntpdate);
	//     Docs/Kernel.md (Time)
	//   A step, no slewing; the monotonic clock doesn't move.
	SET_CLOCK = FIRST + 17,
	// MAP_PAGES: map new pages of the program's own at an address it chooses, or a shared block's
	// pages (with a token).
	//   EBX (RDI): the address (of a page)
	//   ECX (RSI): how many pages
	//   EDX (RDX): 0 for private pages; else a token (TOKEN) for memory shared between programs
	//   -> 0: mapped; CLAIMED: another program claimed the token; ERROR if no program runs, the
	//     address isn't a page's, the count is 0, a page is taken already, the range isn't all in
	//     the room for them, memory runs out (then none is mapped), or for a token: unknown, or
	//     the wrong size
	//   Runs on: the boot processor
	//   See: qos/runtime/pages.h (qos::runtime::map_pages, map_shared_pages; bin/linux's mmap,
	//     libposix's memfd_create memory); Docs/Kernel.md, Docs/SharedMemory.md
	//   The room: from the start of the user range (0x400000; in the 64-bit image 0x10000) up to
	//     the heap (0x10000000; 0xC0000000 for a program whose heap lies above 4GB, bin/linux),
	//     and in a 64-bit program also 4GB to 0x800000000000 outside its heap.
	//   Private pages (EDX = 0): zeroed, writable, not executable; the program's until UNMAP_PAGES
	//     or its end.
	//   With a token: the block's pages are never executable, writable only with a writable
	//     token. The first program to map a token claims it (only it maps with it after). A block
	//     without pages gets ECX new zeroed ones; one with pages is mapped whole (ECX: its size);
	//     at the address where the caller mapped it already, more pages extend that mapping (with
	//     a writable token: the block grows). Its frames go with the block's last mapping.
	MAP_PAGES = FIRST + 18,
	// PROTECT_PAGES: change the rights of pages MAP_PAGES made.
	//   EBX (RDI): the address (of a page)
	//   ECX (RSI): how many pages
	//   EDX (RDX): a Protection: READ_ONLY, WRITABLE, EXECUTABLE (and read only) or WRITABLE_CODE
	//   -> 0; ERROR, with nothing changed, if one of the pages isn't MAP_PAGES's, or the program
	//     has threads (their cores would go on with the old rights); shared pages never
	//     EXECUTABLE, WRITABLE only with a writable token
	//   Runs on: the caller's core
	//   See: qos/runtime/pages.h (qos::runtime::protect_pages; bin/linux's mprotect);
	//     Docs/Kernel.md, Docs/LinuxPrograms.md
	//   Never writable and executable at once, but for WRITABLE_CODE: only a program signed for
	//     it (Docs/Signing.md) that hasn't given it up (programs::drop_jit), also
	//     with threads; pages of the range that aren't there come zeroed when first touched. On
	//     the caller's core because its TLB must forget the old rights.
	PROTECT_PAGES = FIRST + 19,
	// LINUX_ENTRY: set where the program's system calls with Linux's numbers (below FIRST) go.
	//   EBX (RDI): the address of the program's own entry for them; 0: none, as at the start
	//   -> 0; ERROR when no program runs
	//   Runs on: the caller's core
	//   See: Src/user/linux/initial_stack.cpp (bin/linux); Docs/LinuxPrograms.md
	//   From then on an INT 0x80 with a number below FIRST goes there as if the program had called
	//     it: every register as it was, the address behind the INT 0x80 on the stack. In the
	//     64-bit image the same for a SYSCALL instruction (how x86_64 Linux programs call):
	//     the address behind it at [RSP], the program's RSP at [RSP + 8], below its red zone (128
	//     bytes). Without an entry such numbers are unknown (ERROR).
	LINUX_ENTRY = FIRST + 20,
	// SET_THREAD_BASE: set the base of the calling thread's thread-local storage (GS in 32-bit
	// programs, FS in 64-bit ones), or in 64-bit programs GS's (a layer's: bin/linux).
	//   EBX (RDI): the address: gs:[n] (64-bit: fs:[n]) is address + n
	//   ECX (RSI): which: 0 the thread's storage; 1 (64-bit only) GS's base, which Linux programs
	//     don't use: bin/linux's per thread, for its own stack (system_calls.cpp)
	//   -> 32-bit: the selector to load into GS (only once the thread has loaded it does the base
	//     apply); 64-bit: 0 (FS's base is set at once); ERROR when no program runs, or for an
	//     unknown which (1 in a 32-bit program)
	//   Runs on: the caller's core
	//   See: qos/runtime/thread_storage.h (qos::runtime::thread_storage::use); bin/linux (Linux's
	//     set_thread_area, arch_prctl); Docs/Threads.md
	//   For this thread only: 0 at the start of each thread, unless threads::start was given one
	//     (qos/modules/threads.h); kept when tasks switch on a shared core. On the caller's core
	//     because it is that core's GDT entry (32-bit) or FS base.
	SET_THREAD_BASE = FIRST + 21,
	// UNMAP_PAGES: give back pages MAP_PAGES made, and free their memory.
	//   EBX (RDI): the address (of a page)
	//   ECX (RSI): how many pages
	//   -> 0; ERROR, with all still there, as for PROTECT_PAGES (a page not MAP_PAGES's, the
	//     program has threads)
	//   Runs on: the caller's core
	//   See: qos/runtime/pages.h (qos::runtime::unmap_pages; bin/linux's munmap); Docs/Kernel.md,
	//     Docs/SharedMemory.md
	//   Shared pages only as one whole mapping; a block's frames go with its last mapping. On the
	//     caller's core because its TLB must forget each page before its frame is anyone else's.
	UNMAP_PAGES = FIRST + 22,
	// COPY_PROGRAM: start a copy of the calling program, which goes on at a given address (fork).
	//   EBX (RDI): the address where the copy starts
	//   ECX (RSI): the copy's stack pointer there
	//   EDX (RDX): a qos::run::Sharing: where the copy may run
	//   -> the new program's number; else qos::run::NO_COPY (0x80000000) plus a qos::run::Result:
	//     INVALID (an unknown sharing, an address outside the caller), OVER_LIMIT (the family's
	//     limit PROGRAMS), LIST_FULL, NO_CORE, NO_MEMORY (also over the limits DATA or
	//     ADDRESS_SPACE), STREAMS; checked before anything is copied
	//   Runs on: the caller's core (it takes the caller's GS and its base there, and hands the
	//     rest to the boot processor)
	//   See: qos/runtime/programs.h (qos::runtime::copy; libposix's fork); Docs/StartingPrograms.md
	//   The copy has the caller's memory as it is now (its own from then on), the same libraries,
	//     heap, limits, clearance, standard streams (with their positions), mounts of fs and
	//     LINUX_ENTRY; it starts with that stack, the caller's GS and its base, every other
	//     register as at a program's start (the caller keeps what it needs on the stack). Not
	//     copied: what modules keep by program number (sockets, the mailbox with its
	//     subscriptions), CPU time. Only the calling thread goes on in the copy.
	COPY_PROGRAM = FIRST + 23,
	// TOKEN: make a token for a new block of memory shared between programs, or derive one for
	// the same block with a given right to give to another program.
	//   EBX (RDI): 0 for a new block; else a token of the caller's to derive from
	//   ECX (RSI): only when deriving: a Protection, READ_ONLY or WRITABLE
	//   -> a token (MIN_TOKEN..MAX_TOKEN of qos/kernel/shared_pages.h, random); ERROR if no
	//     program runs, the generator was never seeded, memory runs out, or (deriving) the token
	//     isn't a creator's token the caller holds, or the right is EXECUTABLE
	//   Runs on: the boot processor
	//   See: qos/runtime/pages.h (qos::runtime::make_token, derive_token; libposix's
	//     memfd_create); Docs/SharedMemory.md
	//   A new token (EBX = 0) is for a new block without pages, writable, the caller's; MAP_PAGES
	//     with it gives the block its pages. A derived token is for one other program: the first
	//     to map it claims it. A token never mapped goes with its block; a block never mapped with
	//     its creator.
	TOKEN = FIRST + 24,
	// EXIT_THREAD: end the calling thread; the program goes on, unless it is its main thread.
	//   EBX (RDI): the exit value, which threads::join gives (the main thread's: the program's
	//     exit code)
	//   -> doesn't return; ERROR when no program runs (called by the kernel itself)
	//   Runs on: the caller's core
	//   See: qos/runtime/threads.h (qos::runtime::threads::exit_thread); qos/modules/threads.h
	//     (threads::exit, the same as a module call); Docs/Threads.md
	//   The main thread's end is the program's: every other thread ends with it.
	EXIT_THREAD = FIRST + 25,
	// INTERRUPT_AT: interrupt the calling thread at a time, once: it goes on at an entry of its
	// own, wherever it then is in ring 3.
	//   EBX (RDI): the entry
	//   ECX (RSI): pointer to a syscall::Interrupted, written as it happens: where the thread was
	//   EDX (RDX): when, in nanoseconds of MONOTONIC_CLOCK (passed already: at once); 0: not any more
	//   -> 0; ERROR if no program runs, an address isn't the caller's, or in a 32-bit program
	//     (the time doesn't fit)
	//   Runs on: the caller's core (its timer)
	//   See: Src/user/linux/threads.cpp (bin/linux: alarm, setitimer, timer_settime);
	//     Docs/Cooperative.md
	//   One per thread: a new one replaces it; a new thread and a copy of the program have none.
	//     The entry finds every register as it was but the instruction pointer and flags (DF
	//     clear), the stack pointer too: nothing is written to the stack. In a system call or
	//     module call at that time, or on a shared core another program: as soon as the thread is
	//     back in ring 3. Nobody else gets the core by it.
	INTERRUPT_AT = FIRST + 26,

	DEBUG_FIRST = 0xDEB00000,	// debug calls from here on
	// DEBUG_PRINT: debug only: print text on QKernel's output (screen and serial port), for testing.
	//   EBX (RDI): pointer to the text
	//   ECX (RSI): its length
	//   -> the length printed; ERROR if the text isn't in the caller's memory
	//   Runs on: the boot processor
	//   See: qos/runtime/debug.h (its wrapper is switched off: programs print through
	//     qos/runtime/stream.h); Docs/Kernel.md
	DEBUG_PRINT = DEBUG_FIRST,
	// DEBUG_SYMBOLS: debug only: print every registered module and its exports (Id and mangled
	// name).
	//   -> the number of symbols
	//   Runs on: the boot processor
	//   See: qos/runtime/debug.h (qos::runtime::debug_symbols); Docs/Kernel.md
	DEBUG_SYMBOLS,
	// DEBUG_PAGES: debug only: print a program's address space on QKernel's output (screen and
	// serial port).
	//   EBX (RDI): the program's number; 0: the caller
	//   -> 0 and the pages printed, as runs: from, to, how many, user or kernel, rights, flags
	//     (by-program, shared, caching), their frames, and the part of the layout they are in
	//     (qos::programs::print_pages); ERROR if none runs with that number
	//   Runs on: the boot processor
	//   See: qos/runtime/debug.h (qos::runtime::debug_pages); Docs/UserPrograms.md
	//   Any program's: only for debugging.
	DEBUG_PAGES,
};

// INTERRUPT_AT's: where the thread was interrupted
struct Interrupted {
	std::uintptr_t instruction, stack, flags;
};

constexpr std::uint32_t ERROR = 0xFFFFFFFF;	// -1

// CLOCK's clocks
constexpr std::uint32_t UTC_CLOCK = 0;
constexpr std::uint32_t MONOTONIC_CLOCK = 1;

// SET_CLOCK's answers besides 0 and ERROR
constexpr std::uint32_t RTC_NOT_SET = 1;
constexpr std::uint32_t NOT_ALLOWED = 2;

// MAP_PAGES' answer besides 0 and ERROR: another program claimed the token
constexpr std::uint32_t CLAIMED = 3;

// PROTECT_PAGES' third argument; all are readable
enum class Protection : std::uint32_t {
	READ_ONLY = 0,
	WRITABLE = 1,
	EXECUTABLE = 2,
	WRITABLE_CODE = 3,	// writable and executable; only for a program signed for it
};

// Where a program finds the trampoline of a module export (LOOKUP's Id): one
// page of TRAMPOLINE_SIZE-byte stubs (mov eax, Id; int 0x81; ret), mapped
// read-only in every program (written by qos::symbols, qos/kernel/symbols.h)
constexpr std::uintptr_t TRAMPOLINES = 0xDFF00000;
constexpr std::uint32_t TRAMPOLINE_SIZE = 8;
constexpr std::uint32_t TRAMPOLINE_COUNT = 4096 / TRAMPOLINE_SIZE;
constexpr std::uintptr_t trampoline_address(const std::uint32_t id)
{
	return TRAMPOLINES + id * TRAMPOLINE_SIZE;
}

#if defined(__x86_64__)
// Stack frame built by SYSCALL_ENTRY (64-bit, Src/include/syscall.inc) and
// the CPU, lowest address first
struct Frame {
	std::uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
	std::uint64_t rdi, rsi, rbp, rbx, rdx, rcx, rax;
	std::uint64_t rip, cs, rflags;
	std::uint64_t user_rsp, user_ss;	// always, in 64-bit mode
};
#else
// Stack frame built by SYSCALL_ENTRY and the CPU, lowest address first
struct Frame {
	std::uint32_t es, ds;
	std::uint32_t edi, esi, ebp, esp_unused, ebx, edx, ecx, eax;	// PUSHAD order
	std::uint32_t eip, cs, eflags;
	std::uint32_t user_esp, user_ss;	// only when called from ring 3
};
#endif

// A frame's parts by their role. The call's number on entry and its result
// on return: EAX (64-bit: RAX); a module call's Id
constexpr std::uintptr_t &number_or_result(Frame &frame)
{
#if defined(__x86_64__)
	return frame.rax;
#else
	return frame.eax;
#endif
}
constexpr std::uintptr_t number_or_result(const Frame &frame)
{
#if defined(__x86_64__)
	return frame.rax;
#else
	return frame.eax;
#endif
}

// A system call's arguments 0, 1, 2: EBX, ECX, EDX (64-bit: RDI, RSI, RDX,
// as a System V call has them, Docs/LongMode.md)
constexpr std::uintptr_t argument(const Frame &frame, const std::uint32_t index)
{
#if defined(__x86_64__)
	return index == 0 ? frame.rdi : index == 1 ? frame.rsi : frame.rdx;
#else
	return index == 0 ? frame.ebx : index == 1 ? frame.ecx : frame.edx;
#endif
}

// The caller's stack pointer in ring 3
constexpr std::uintptr_t &user_stack(Frame &frame)
{
#if defined(__x86_64__)
	return frame.user_rsp;
#else
	return frame.user_esp;
#endif
}
constexpr std::uintptr_t user_stack(const Frame &frame)
{
#if defined(__x86_64__)
	return frame.user_rsp;
#else
	return frame.user_esp;
#endif
}

#if defined(__x86_64__)
// A System V call's integer argument registers 0..5 (RDI, RSI, RDX, RCX,
// R8, R9): where a module call's first words are
constexpr std::uint32_t REGISTER_WORDS = 6;
constexpr std::uintptr_t register_word(const Frame &frame, const std::uint32_t index)
{
	const std::uint64_t words[REGISTER_WORDS] = {frame.rdi, frame.rsi, frame.rdx, frame.rcx, frame.r8, frame.r9};
	return words[index];
}
#endif

// Install the INT 0x80 gate (DPL 3)
QOS_CALL void init();

} // namespace qos::syscall

QOS_C_CALL void syscall_handler(qos::syscall::Frame *frame);
