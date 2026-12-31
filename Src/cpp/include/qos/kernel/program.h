#pragma once

// Loading and running user programs (QKernel).
//
//   qos::program::Program program;
//   qos::program::Failure failure;
//   if (qos::program::load(files, "bin/ls"sv, arguments, program, failure)) {
//       const auto code = qos::program::run(program);
//       qos::program::unload(program);
//   }
//
// load() reads an ELF executable of QKernel's own width through Files (the disk,
// programs/detail/starting.cpp's DiskFiles) a piece at a time: the ELF header, the program headers
// (at most MAX_PROGRAM_HEADERS), then each segment straight into its
// pages, so no buffer holds the whole file and its size is not limited.
// The shared libraries it needs are loaded and linked the same way
// (qos/kernel/linker.h). It creates an address space for it, maps every PT_LOAD
// segment at its address (pages zeroed, the file's bytes read in, the
// rest stays zero: .bss), makes segments
// without PF_W read-only, and maps a stack below STACK_TOP. Every value
// from the file is checked: segments must lie in the user range and in
// the file. Segments must not share pages (user.ld aligns them). It must
// have QOS's note with QKernel's system call version
// (qos/abi/program_note.h).
//
// Imports: a program linked against shared libraries or a module's import
// library has a PT_DYNAMIC. Before the read-only segments become
// read-only, the linker (qos/kernel/linker.h) loads the libraries and
// binds every import: to a library's symbol, or to a module export's
// trampoline; the GOT is in the read-only segment (user.ld), so the
// program can't change it afterwards. DT_INIT_ARRAY / DT_PREINIT_ARRAY,
// and the libraries' init arrays, are run by the program's own _start
// (Src/user/runtime/crt0.cpp): QKernel runs nothing of a program.
//
// Name and arguments: load() writes them at the top of the stack in the
// layout of qos/abi/arguments.h, and stack_top points below them (at the dummy
// return address), so the program's _start receives the block as its
// parameter. Too many or too long refuse the program.
//
// Every program also gets the trampoline page at symbols::TRAMPOLINES
// (read-only, shared); a segment that covers it is refused.

#include "qos/qos.h"
#include "qos/abi/arguments.h"
#include "qos/abi/limits.h"
#include "qos/abi/syscall.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program_identity.h"
#include "qos/kernel/shared_pages.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/usermode.h"
#include "qos/kernel/users.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::tasks {
struct Waiter;	// qos/kernel/tasks.h
}

namespace qos::linker {
struct Linked;	// qos/kernel/linker.h
}

namespace qos::program {

constexpr std::uintptr_t STACK_TOP = symbols::TRAMPOLINES;	// right below the trampoline page
constexpr std::uint32_t STACK_PAGES = limits::DEFAULTS.stack.current / paging::PAGE_SIZE;

// The heap area: grow_heap() maps pages from HEAP_START upwards. Program
// segments may not lie in it.
constexpr std::uintptr_t HEAP_START = 0x10000000;
constexpr std::uintptr_t HEAP_END = 0xC0000000;
// Address space layout randomisation (load()): the heap starts up to
// HEAP_SHIFT_PAGES (256MB) above HEAP_START, the stack ends up to
// STACK_SHIFT_PAGES below STACK_TOP (the room RLIMIT_STACK's maximum
// leaves beside what is mapped), its first argument a random 16-byte step
// below that; each from QKernel's generator, none without a seed
constexpr std::uint32_t HEAP_SHIFT_PAGES = 0x10000;
constexpr std::uint32_t STACK_SHIFT_PAGES =
	(limits::DEFAULTS.stack.maximum - limits::DEFAULTS.stack.current) / paging::PAGE_SIZE;

// The stacks of the program's threads (allocate_thread_stack): a slot of
// THREAD_STACK_SLOT bytes each, the stack at the top of its slot, the rest
// of the slot never mapped (at least a page: an overflow faults). Program
// segments may not lie in it.
constexpr std::uintptr_t THREAD_STACKS_START = HEAP_END;
constexpr std::uint32_t THREAD_STACK_SLOT = 0x400000;	// 4MB
constexpr std::uint32_t THREAD_STACK_SLOTS = 64;	// Program::thread_stacks has a bit for each
constexpr std::uint32_t MAX_THREAD_STACK = THREAD_STACK_SLOT - paging::PAGE_SIZE;
constexpr std::uintptr_t THREAD_STACKS_END = THREAD_STACKS_START + THREAD_STACK_SLOTS * THREAD_STACK_SLOT;

// The shared libraries' area (qos/kernel/linker.h): between the threads'
// stacks and the largest stack. Program segments may not lie in it either.
constexpr std::uintptr_t LIBRARY_START = THREAD_STACKS_END;
static_assert(LIBRARY_START == 0xD0000000);
constexpr std::uintptr_t LIBRARY_END = STACK_TOP - limits::DEFAULTS.stack.maximum;
static_assert(LIBRARY_START < LIBRARY_END);

static_assert(limits::DEFAULTS.stack.current % paging::PAGE_SIZE == 0);
static_assert(STACK_TOP - limits::DEFAULTS.stack.maximum >= HEAP_END, "the largest stack stays above the heap");
static_assert(limits::DEFAULTS.data.current == HEAP_END - HEAP_START);
#if !defined(__x86_64__)
static_assert(limits::DEFAULTS.address_space.current == paging::USER_END - paging::USER_START);
#endif

constexpr std::uint32_t MAX_PROGRAM_HEADERS = 16;

// Where load() reads the program and its libraries from
class Files {
public:
	// Whether a regular file is at path (where the linker searches; no
	// signature is checked)
	virtual bool exists(std::string_view path) const = 0;
	// The size in bytes of the regular file at path; false if there is none
	virtual bool size(std::string_view path, std::uint32_t &size) const = 0;
	// Exactly into.size() bytes of the file at path from offset into into;
	// false if not
	virtual bool read(std::string_view path, std::uint32_t offset, std::span<char> into) const = 0;
	// Signatures (qos/kernel/signatures.h; the disk's own files check none):
	// whether what was read of path was checked against its signature, so
	// a library's snapshot made from it is checked too
	virtual bool is_checked(std::string_view path) const;
	// Whether a library whose snapshot others made without checking it may
	// be used by this load (if not, why is printed)
	virtual bool may_share_unchecked(std::string_view path) const;
	// Whether a file was refused for its signature (why is printed)
	virtual bool has_refused() const;
	// Whether the program is signed for memory writable and executable at
	// once, and it and every library it loaded were checked
	virtual bool allows_writable_code() const;

protected:
	~Files() = default;	// not deleted through Files
};

// A program's CPU time: TSC cycles it was the running program on a core
// (each of its threads on its own), less the cycles that core was halted
// meanwhile; while it runs, each core's share since it began there is added
// on reading (cycles_of). Kept outside Program in a zeroed table of the
// caller's (programs::run's): Program has defaults, so its table is in
// .data, which QKernel's file can't spare. Also the processors its threads
// ran on (a bit per processor number), for counting what they did there
// (the module perf, data/bin/perfstat).
constexpr std::uint32_t USAGE_PROCESSORS = 256;	// cpu::APIC_IDS: as many as can run (program.cpp checks)
struct Usage {
	std::uint64_t cycles;
	std::uint8_t processors[USAGE_PROCESSORS / 8];
};

struct Program {
	paging::Space space;
	std::uintptr_t entry;
	std::uintptr_t stack_top;
	std::uintptr_t heap_end;	// the heap is [heap_start, heap_end)
	std::uint32_t number;	// its number: 1, 2, ... in load order, never reused
	std::uint32_t clearance = 0;	// the clearance it runs with (::programs::CLEARANCE_...): set by the starter
	std::uint32_t parent = 0;	// the program that started it (RUN), ::programs::NONE if none did
	std::uint32_t family = 0;	// the number of the first program it descends from (itself if none started it)
	// END or a thread's EXIT asked for its end, or its main thread ended (threads::end_all): set
	// on any core, read on its own cores at each system call and module call
	// and on apic::END_VECTOR (only atomically)
	std::uint32_t is_ending = 0;
	std::uint32_t ending_code = 0;	// what its main thread then ends with (set before is_ending)
	limits::Limits limits = limits::DEFAULTS;	// limit() reads and sets them
	// The shared libraries it uses (on the kernel heap, its own:
	// linker::release when it goes); nullptr: none
	linker::Linked *libraries = nullptr;
	Usage *usage = nullptr;	// where its CPU time is counted (nullptr: not counted)
	// Its main thread ended and waits there for the others (threads::end_all;
	// under the threads' table lock)
	tasks::Waiter *threads_ended = nullptr;
	// The slots of the thread stack area its threads' stacks hold (a bit
	// each); a slot given back keeps its pages for the next stack (only
	// the boot processor changes it: allocate_thread_stack)
	std::uint64_t thread_stacks = 0;
	std::uintptr_t linux_entry = 0;	// where its INT 0x80s with Linux's numbers go (LINUX_ENTRY), 0: nowhere
	std::uintptr_t heap_start = HEAP_START;	// the heap is [heap_start, heap_end): load() picks it
	// How far the heap may grow: HEAP_END, or for a program whose image is
	// above 4GB (64-bit: bin/linux, far from its Linux program's addresses)
	// as far as that area is big, after its image (load(), is_far)
	std::uintptr_t heap_limit = HEAP_END;
	// GS and its base at its start: none, or for a copy its original's
	// (COPY_PROGRAM: the copy's memory has the same addresses)
	usermode::ThreadData thread_data = usermode::NO_THREAD_DATA;
	users::User user = {};	// whose it is; its groups go with free_memory
	// It is signed for memory writable and executable at once, and hasn't
	// given that up (qos/kernel/writable_code.h); a copy has it as its original
	bool may_write_code = false;
};

// Why load() failed, as far as it says more than "not valid"
struct Failure {
	// The first import that no module exports (its mangled name, cut off
	// at MAX_MANGLED_NAME); empty if that wasn't the problem
	symbols::Unresolved import;
	// The name and arguments don't fit (qos::arguments::MAX_BYTES,
	// MAX_COUNT)
	bool arguments_too_big;
	// A file couldn't be read (a disk error, or shorter than it said)
	bool read_failed;
	// What the program is, if it isn't one for this QOS
	// (qos/kernel/program_identity.h); else Identity::QOS
	Identity identity;
	// A shared library that isn't there (its path, cut off at
	// MAX_MANGLED_NAME); empty if that wasn't the problem
	symbols::Unresolved library;

	constexpr std::string_view missing_library() const { return library.view(); }

	constexpr std::string_view unresolved_import() const { return import.view(); }
};

// Load the program at path (which is also its name, argv[0]). False if
// it isn't a valid program, can't be read (failure says so), a library is
// missing or an import can't be resolved (failure names it), the arguments
// are too big (failure says so) or memory runs out; then nothing is left
// allocated. path, arguments, parent (the program that starts it,
// ::programs::NONE if none does) and clearance (the one it runs in) are copied
// onto the program's stack.
QOS_CALL bool load(const Files &files, std::string_view path, std::span<const std::string_view> arguments,
	std::uint32_t parent, std::uint32_t clearance, Program &program, Failure &failure);

// For the loaders (this one, the linker): in the active space, map zeroed
// pages over [start, end) where none are mapped yet, USER | WRITABLE plus
// flags (paging::NO_EXECUTE or not); false if memory runs out. And take
// write access from the mapped pages of [start, end).
QOS_CALL bool map_user_pages(std::uintptr_t start, std::uint64_t end, std::uint32_t flags);
QOS_CALL void make_user_read_only(std::uintptr_t start, std::uint64_t end);

// Why a program has no copy
enum class NotCopied : std::uint8_t {
	COPIED,
	NO_MEMORY,	// not enough free frames, or as much memory again is over its limits DATA or ADDRESS_SPACE
};

// Make copy a copy of the running program original (COPY_PROGRAM,
// qos/abi/syscall.h), started by it, that begins at entry with the stack
// pointer stack. On the boot processor as original, which waits meanwhile.
// Nothing is copied if it can't be all.
QOS_CALL NotCopied copy(const Program &original, std::uintptr_t entry, std::uintptr_t stack, Program &copy);

// Run it in ring 3 until it exits; returns its exit code
QOS_CALL std::uint32_t run(Program &program);

// The same from entry with ESP = user_stack_top (one of its threads,
// qos/kernel/threads.h) and thread_base as GS's base (THREAD_DATA in GS,
// as after SET_THREAD_BASE; 0: none, GS the plain data selector): until
// that flow calls EXIT (or faults)
QOS_CALL std::uint32_t run_from(Program &program, std::uintptr_t entry, std::uintptr_t user_stack_top,
	std::uintptr_t thread_base);

// The program run() is running (also during its system calls and module
// calls), nullptr if none; on the boot processor, the program whose system
// call it carries out (act_for)
QOS_CALL const Program *current();

// The same, to change it: the program whose call this processor handles
QOS_CALL Program *caller();

// On the boot processor, while it carries out a system call handed over
// by program's processor (qos/kernel/forwarded_calls.h): current() is
// program (nullptr: none again); its CPU time isn't counted here. The one
// before.
QOS_CALL Program *act_for(Program *program);

// The program running on this processor, replaced by program (for
// qos::tasks, switching programs on a shared core); the one before
QOS_CALL Program *swap_running(Program *program);

// The program's CPU time in TSC cycles so far (Program::cycles, plus the
// running share if it is the running program on its core now)
QOS_CALL std::uint64_t cycles_of(const Program &program);

// Whether one of the program's threads has run on processor number cpu
// (Usage::processors; false when it isn't counted)
QOS_CALL bool has_run_on(const Program &program, std::uint32_t cpu);

// Grow the running program's heap by pages: zeroed, USER and writable
// pages right after its current end, all of them or none. Returns the
// address of the first new page (with 0 pages: the current end), 0 if no
// program is running, the heap would pass HEAP_END or the program's DATA
// limit (with its held blocks: data_room()), there aren't that many free
// frames, or frames run out meanwhile (then nothing of this call stays
// mapped). A request too big is refused
// before anything is mapped, so it can't take the machine's memory away
// from the other programs even for a moment. The pages go when the
// program's space does.
QOS_CALL std::uintptr_t grow_heap(std::uint32_t pages);
// count new pages of the running program from address (MAP_PAGES,
// qos/abi/syscall.h): zeroed, writable, not executable; all or none. On the
// boot processor as the program.
QOS_CALL bool map_pages(std::uintptr_t address, std::uint32_t count);
// The same range with the block of token instead (MAP_PAGES with a token,
// qos/kernel/shared_pages.h)
QOS_CALL shared_pages::Mapped map_shared_pages(std::uintptr_t address, std::uint32_t count, std::uint32_t token);
// Their protection from now on (PROTECT_PAGES), on the program's own
// processor: its TLB is the one that must forget the old one. False, with
// nothing changed, if one isn't from map_pages or the program has threads.
// WRITABLE_CODE is writable_code::allow, also with threads.
QOS_CALL bool protect_pages(std::uintptr_t address, std::uint32_t count, syscall::Protection protection);
// Shared pages: never EXECUTABLE, WRITABLE only with a writable token.
// Unmap them and free their frames (UNMAP_PAGES), likewise on the program's
// own processor: it forgets each page before its frame is anyone else's.
// False, with nothing changed, in the same cases. Shared pages: only a
// whole mapping, whose frames go with the block's last mapping.
QOS_CALL bool unmap_pages(std::uintptr_t address, std::uint32_t count);
// A stack of size bytes (rounded up to pages, at most MAX_THREAD_STACK)
// for a thread of the running program, in a free slot of the thread stack
// area: its top (16-byte aligned), 0 if no program is running, size is 0
// or too big, every slot is taken or memory runs out. Zeroed pages when
// new; a slot given back before keeps its pages, so the next stack there
// may hold what the last one left (the same program's). Never unmapped
// while the program runs (no TLB shootdown needed: its threads run on
// several cores); the pages go when its space does. On the boot processor
// as the program (act_for), as grow_heap.
QOS_CALL std::uintptr_t allocate_thread_stack(std::uint32_t size);
// Give back the slot of the stack whose top allocate_thread_stack returned
// (its pages stay mapped); false if it isn't one in use. On the boot
// processor as the program.
QOS_CALL bool release_thread_stack(std::uintptr_t top);

// The limit of resource of program (a running one: on a core or resting as a
// task; nullptr: NO_SUCH_PROGRAM) into old_limit; then, if new_limit isn't
// nullptr, set to it. Raising maximum is refused, as is current above
// maximum; who may change whose limits is the system call's to check
// (programs::may_act_on). The heap limit (DATA) counts for grow_heap()
// from then on; STACK only at load.
QOS_CALL limits::Result limit(Program *program, limits::Resource resource, const limits::Limit *new_limit,
	limits::Limit &old_limit);

// The bytes program may still take against its DATA limit after its heap,
// 0 if none: the held blocks charged to it (its /tmp,
// qos/kernel/shared_pages.h) count there too, and grow_heap() counts them
QOS_CALL std::uint64_t data_room(const Program &program);

// It exited with exit_code: free what it owned in the event system and
// announce that it ended (programs::ENDED on programs::TOPIC, with the exit
// code, qos/modules/programs.h). Its memory stays: free_memory()
QOS_CALL void end(const Program &program, std::uint32_t exit_code);

// Free its address space and its frames, once it no longer runs (the
// boot processor does it: programs::run)
QOS_CALL void free_memory(const Program &program);

// end() with programs::FAILED, then free_memory(): a program that was
// loaded but never ran
QOS_CALL void unload(const Program &program);

} // namespace qos::program
