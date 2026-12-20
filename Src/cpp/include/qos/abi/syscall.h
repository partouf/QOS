#pragma once

// System calls (QKernel): INT 0x80, entry code in Src/include/syscall.inc.
//
// Convention (as in Linux): EAX = number, EBX, ECX, EDX = arguments,
// EAX = result. Unknown numbers return ERROR. The numbers are QOS's own,
// from FIRST on (not Linux's).
//
// Where they are carried out: on the boot processor, which does the
// kernel's work (the call is handed over from the program's processor,
// which rests until the answer comes: Src/cpp/kernel/syscalls/forwarded_calls.cpp),
// except the calls that act on the caller's own core or only read: EXIT,
// YIELD and EVENT_WAIT (they wait or end the program there), PROGRAM and
// CLOCK (they only read), LINUX_ENTRY (it only keeps the address), SET_THREAD_BASE (that core's GDT), PROTECT_PAGES and
// UNMAP_PAGES (that core's TLB must forget the old rights or pages);
// COPY_PROGRAM reads the caller's GS there and hands the rest over.
// Docs/StartingPrograms.md.
//
//   EXIT         EBX = exit code: end the calling program; the kernel's
//                qos::usermode::run() returns the code. With no program
//                running (called from the kernel itself) it returns ERROR.
//   LOOKUP       EBX = name, ECX = length -> EAX = Id of the module
//                export with that Itanium-mangled name ("_ZN7testmod3addEjj",
//                qos/kernel/symbols.h), or ERROR. Call it through INT 0x81
//                (qos::runtime::call).
//   GROW_HEAP    EBX = pages -> EAX = address of the first of that many new
//                zeroed, writable pages at the end of the program's heap
//                (qos::program::grow_heap; 0 pages: the current end), or
//                ERROR. The pages are the program's until it exits.
//   LIMITS       EBX = pointer to a qos::limits::Request -> EAX = a
//                qos::limits::Result: the resource limit of the caller or
//                of another running program (by its number), read into
//                old_limit and, with has_new_limit, set to new_limit
//                (qos/abi/limits.h; the C library's prlimit)
//   CLOCK        EBX = UTC_CLOCK or MONOTONIC_CLOCK, ECX = pointer to a
//                std::int64_t -> EAX = 0 and the time in nanoseconds
//                written there (UTC: since 1970-01-01, POSIX time;
//                monotonic: since QKernel started), ERROR for another
//                clock or a pointer outside the caller's memory
//                (qos/kernel/clock.h; the C library's gettimeofday,
//                clock_gettime)
//   SET_CLOCK    EBX = pointer to a std::int64_t, nanoseconds since
//                1970-01-01 UTC -> EAX = 0: the UTC clock is set to it (a
//                step; the monotonic clock doesn't move) and so is the RTC,
//                RTC_NOT_SET: the clock is set but the RTC couldn't take
//                it, NOT_ALLOWED for a program of a group above
//                programs::GROUP_DAEMONS, ERROR for a negative time or a
//                pointer outside the caller's memory (the C library's
//                clock_settime, settimeofday)
//   MAP_PAGES    EBX = address (of a page), ECX = pages, EDX = 0 -> EAX =
//                0: that many new zeroed pages from there, writable, not
//                executable; ERROR if one is taken already, they don't all
//                lie between the start of the user range (0x400000; in the
//                64-bit image 0x10000) and 0x10000000 (below the heap), or
//                in a 64-bit program between 4GB and 0x800000000000, or
//                memory runs out (then none is mapped). The program's until
//                it exits.
//                EDX = a token (TOKEN): memory shared between programs
//                (qos/kernel/shared_pages.h, Docs/SharedMemory.md), its
//                pages never executable, writable only with a writable
//                token. The first program to map a token claims it (only
//                it maps with it after). A token's block without pages
//                gets these, new and zeroed; one with pages is mapped whole
//                (pages: its size); at the address where the caller mapped
//                it already, more pages extend that mapping (with a
//                writable token: the block grows). -> 0, CLAIMED if another
//                program claimed the token, ERROR as above, for an unknown
//                token or the wrong size. Its frames go with the block's
//                last mapping (UNMAP_PAGES of a whole mapping, a program's
//                end).
//   PROTECT_PAGES EBX = address (of a page), ECX = pages, EDX = a
//                Protection -> EAX = 0: pages MAP_PAGES made are now
//                READ_ONLY, WRITABLE or EXECUTABLE (and read only: never
//                writable and executable at once); ERROR if one of them
//                isn't MAP_PAGES's, or the program has threads (the other
//                cores would go on with the old rights).
//   UNMAP_PAGES  EBX = address (of a page), ECX = pages -> EAX = 0: pages
//                MAP_PAGES made are gone and their memory is free again;
//                ERROR as for PROTECT_PAGES (then all are still there).
//                Shared pages only as one whole mapping.
//   TOKEN        EBX = 0 -> EAX = a token (MIN_TOKEN..MAX_TOKEN, random)
//                for a new block without pages, writable, the caller's;
//                EBX = such a token, ECX = a Protection (READ_ONLY or
//                WRITABLE) -> a new token for the same block with that
//                right, to give to another program (only from the
//                creator's token, by the program that holds it). ERROR if
//                not, or out of memory. A token never mapped goes with its
//                block; a block never mapped with its creator.
//   LINUX_ENTRY  EBX = address (0: none, as at the start) -> EAX = 0: from
//                now on an INT 0x80 of the program with a number below
//                FIRST goes there, as if the program had called it: all
//                registers as they were, the address behind the INT 0x80 on
//                the stack (bin/linux, Docs/LinuxPrograms.md). In the
//                64-bit image the same for a SYSCALL instruction (how
//                x86_64 Linux programs make their calls; QKernel's entry for
//                it builds an INT 0x80's frame, Src/include/syscall.inc):
//                the address behind it at [RSP], the program's RSP at
//                [RSP + 8], below its red zone (128 bytes).
//   SET_THREAD_BASE EBX = address -> EAX = a selector: once the calling
//                thread has loaded it into GS, gs:[n] is address + n, for
//                this thread only. 0 at the start of each thread, unless
//                threads::start was given one (qos/modules/threads.h).
//                (Linux's set_thread_area.)
//   PROGRAM      -> EAX = the calling program's number (1, 2, ...; never
//                reused: qos/modules/programs.h), the C library's getpid
//   YIELD        EBX = microseconds -> EAX = 0. With 0: give the core to
//                the next program on it, if it is a shared core with
//                another (Docs/Cooperative.md), else return at once (the C
//                library's sched_yield). With more: the program waits for
//                something (time: nanosleep) about that long (at most 0.1
//                s): on a shared core the others run meanwhile, and the
//                core naps when all wait; elsewhere the core naps.
//   RUN          EBX = pointer to a qos::run::Request, ECX = pointer to a
//                uint32 -> EAX = a qos::run::Result: STARTED once the
//                program has started (its number written through ECX), else
//                why not, at once (nothing written). Tries once
//                (qos/abi/run.h).
//   STATUS       EBX = a program's number, ECX = pointer to a uint32 ->
//                EAX = a qos::run::Status: RUNNING, ENDED (its exit code
//                written through ECX) or NO_PROGRAM. Answers at once:
//                waiting is the caller's (ask again, YIELD in between).
//   COPY_PROGRAM EBX = address, ECX = stack pointer, EDX = a
//                qos::run::Sharing -> EAX = the number of a new program, a
//                copy of the caller: its memory as it is now, the same
//                libraries, heap, limits, group, standard streams (with their
//                positions) and mounts of fs, LINUX_ENTRY; it starts at
//                that address with that stack and the caller's GS and its
//                base (SET_THREAD_BASE; every other register as at a
//                program's start: the caller keeps what it needs on the
//                stack). Not copied: what modules keep for a program by its
//                number (sockets, the mailbox with its subscriptions), CPU
//                time. Only the calling thread goes on in the copy, as with
//                POSIX's fork (the others' memory is copied as it is). Else
//                qos::run::NO_COPY plus a qos::run::Result: OVER_LIMIT,
//                NO_MEMORY (also over the limits DATA or ADDRESS_SPACE),
//                NO_CORE, LIST_FULL, ...; checked before anything is
//                copied. In programs: qos::runtime::copy (programs.h).
//   END          EBX = a program's number -> EAX = a qos::run::EndResult:
//                ENDING if the caller started it (or one of its
//                starters), or the caller runs in groups 0 to 2 (the
//                daemons: probed) and it in the caller's group or a less
//                privileged one: it and every program started from it end at
//                their next system call or module call, as if killed
//                (exit code 128 + 9); NO_PROGRAM, NOT_ALLOWED. A program
//                that never calls the kernel (a loop of its own) isn't
//                reached. Answers at once: STATUS says when it has ended.
//
// Events (qos/modules/events.h, kernel side qos/kernel/events.h), always on the
// program's own mailbox (made the first time it is needed, removed with
// its topics and subscriptions when the program ends):
//
//   EVENT_CREATE       EBX = name, ECX = length, EDX = flags (0 or
//                      events::MERGE) -> EAX = a new topic, owned
//                      by the program; ERROR if the name is taken, empty or
//                      longer than 24 characters
//   EVENT_FIND         EBX = name, ECX = length -> EAX = the topic, ERROR
//                      if there is none or it is for modules only
//   EVENT_SUBSCRIBE    EBX = topic, ECX = key (events::ANY: all) -> EAX =
//                      a subscription of the program's mailbox, or ERROR
//   EVENT_UNSUBSCRIBE  EBX = subscription -> EAX = 0, ERROR if it isn't
//                      one of the program's
//   EVENT_PUBLISH      EBX = pointer to an events::Event (32 bytes; its
//                      sequence is ignored, the kernel sets it) -> EAX
//                      = 0, ERROR unless the program owns event.topic (or
//                      the kind is reserved)
//   EVENT_RECEIVE      EBX = pointer to 32 bytes -> EAX = 0 and the oldest
//                      event written there, ERROR if there is none
//   EVENT_WAIT         EBX = timeout in timer ticks (100 per second; 0:
//                      none) -> EAX = 0 once an event waits in the
//                      program's mailbox (at once if one does), ERROR on
//                      the timeout or without a mailbox (subscribe first).
//                      Sleeps (hlt) meanwhile; without a timer (no APIC)
//                      the timeout never comes.
//
// Debug calls live in their own range and are not part of the interface
// programs are meant to use:
//
//   DEBUG_PRINT  EBX = pointer, ECX = length -> EAX = length printed.
//                Output for testing only.
//   DEBUG_SYMBOLS  -> EAX = number of symbols. Prints every registered
//                module and its exports (Id and mangled name).
//   DEBUG_PAGES  EBX = a program's number (0: the caller) -> EAX = 0 and
//                its address space printed on QKernel's output (screen and
//                serial port), as runs of pages: from, to, how many, user
//                or kernel, rights, flags (by-program, shared, caching),
//                their frames, and the part of the layout they are in
//                (qos::programs::print_pages); ERROR if none runs with that
//                number. Any program's: only for debugging.
//
// Pointers from programs are checked with paging::user_readable (the
// range lies in the caller's user pages) before the kernel reads them.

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
	EXIT = FIRST,
	LOOKUP = FIRST + 1,
	GROW_HEAP = FIRST + 2,
	EVENT_CREATE = FIRST + 3,
	EVENT_FIND = FIRST + 4,
	EVENT_SUBSCRIBE = FIRST + 5,
	EVENT_UNSUBSCRIBE = FIRST + 6,
	EVENT_PUBLISH = FIRST + 7,
	EVENT_RECEIVE = FIRST + 8,
	EVENT_WAIT = FIRST + 9,
	LIMITS = FIRST + 10,
	CLOCK = FIRST + 11,
	PROGRAM = FIRST + 12,
	YIELD = FIRST + 13,
	RUN = FIRST + 14,
	STATUS = FIRST + 15,
	END = FIRST + 16,
	SET_CLOCK = FIRST + 17,
	MAP_PAGES = FIRST + 18,
	PROTECT_PAGES = FIRST + 19,
	LINUX_ENTRY = FIRST + 20,
	SET_THREAD_BASE = FIRST + 21,
	UNMAP_PAGES = FIRST + 22,
	COPY_PROGRAM = FIRST + 23,
	TOKEN = FIRST + 24,

	DEBUG_FIRST = 0xDEB00000,	// debug calls from here on
	DEBUG_PRINT = DEBUG_FIRST,
	DEBUG_SYMBOLS,
	DEBUG_PAGES,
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
