// Loading and running user programs (see qos/kernel/program.h)
#include "qos/kernel/program.h"
#include "qos/abi/arguments.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/elf.h"
#include "qos/kernel/events.h"
#include "qos/kernel/programs.h"
#include "qos/kernel/randomness.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/linker.h"
#include "qos/kernel/shared_pages.h"
#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/string.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/threads.h"
#include "qos/kernel/usermode.h"

#include <cstdint>
#include <span>

// Internal to this file
namespace qos::program::detail {

bool in_user_range(const std::uint64_t start, const std::uint64_t end)
{
	return start >= paging::USER_START && end <= paging::USER_END && start <= end;
}

bool valid_header(const elf::Header &header, const std::uint32_t size)
{
	return elf::check_header(header, size, elf::TYPE_EXEC) && in_user_range(header.entry, header.entry + 1ull);
}

// Code segments are executable, everything else isn't
std::uint32_t execute_flags(const elf::ProgramHeader &segment)
{
	return (segment.flags & elf::PF_X) != 0 ? 0 : paging::NO_EXECUTE;
}

// Held to change cpu::Cpu::running_program (its own processor) or to reach
// the program there from another processor (limit()), and around a
// program's limits
SpinLock running_lock;
std::uint32_t last_number;	// the number of the program loaded last

// Unmap the pages of [start, end) and free their frames
void unmap_and_free(const std::uintptr_t start, const std::uintptr_t end)
{
	for (std::uintptr_t page = start; page < end; page += paging::PAGE_SIZE) {
		if (const auto frame = paging::frame_at(page); frame != frames::Frame::NONE) {
			paging::unmap(page);
			frames::free(frame);
		}
	}
}

// Whether count pages from address, a page's, lie where a program may map
// its own (map_pages): below the heap, or (64-bit) above 4GB
bool is_room_for_pages(const std::uintptr_t address, const std::uint32_t count)
{
	const auto is_in = [address, count](const std::uintptr_t start, const std::uintptr_t end) {
		return address >= start && address < end && count <= (end - address) / paging::PAGE_SIZE;
	};
#if defined(__x86_64__)
	const bool is_placed = is_in(paging::USER_START, HEAP_START) || is_in(paging::HIGH_USER_START, paging::HIGH_USER_END);
#else
	const bool is_placed = is_in(paging::USER_START, HEAP_START);
#endif
	return address % paging::PAGE_SIZE == 0 && count != 0 && is_placed;
}

// Bytes the name, arguments, libraries and their description take on the stack
std::uint64_t arguments_size(const std::string_view name, const std::span<const std::string_view> arguments,
	const std::uint32_t libraries)
{
	std::uint64_t texts = name.size() + 1;
	for (const auto argument : arguments) {
		texts += argument.size() + 1;
	}
	texts = (texts + 15) & ~std::uint64_t{15};
	return texts + arguments.size() * sizeof(qos::arguments::Argument) + libraries * sizeof(qos::arguments::Library)
		+ sizeof(qos::arguments::Block) + 8;
}

// Write name, arguments and libraries below stack_top (16-byte aligned;
// layout: qos/abi/arguments.h); stack_top becomes the program's initial ESP. The
// stack is mapped and the program's space active; arguments_size() was
// checked.
void write_arguments(const std::string_view name, const std::span<const std::string_view> arguments,
	const std::uint32_t parent, const std::uint32_t group, const linker::Linked &linked, std::uintptr_t &stack_top)
{
	std::uintptr_t at = stack_top;
	const auto put = [&at](const std::string_view text) {
		at -= text.size() + 1;
		memcpy(reinterpret_cast<void *>(at), text.data(), text.size());
		poke<char>(at + text.size(), '\0');
		return qos::arguments::Argument{static_cast<std::uint32_t>(text.size()), static_cast<std::uint32_t>(at)};
	};
	qos::arguments::Block block{};
	block.name = put(name);
	qos::arguments::Argument list[qos::arguments::MAX_COUNT];
	for (std::uint32_t i = 0; i < arguments.size(); ++i) {
		list[i] = put(arguments[i]);
	}
	at &= ~std::uintptr_t{15};
	at -= arguments.size() * sizeof(qos::arguments::Argument);
	memcpy(reinterpret_cast<void *>(at), list, arguments.size() * sizeof(qos::arguments::Argument));
	block.count = arguments.size();
	block.list = at;
	at -= linked.count * sizeof(qos::arguments::Library);
	memcpy(reinterpret_cast<void *>(at), linked.libraries, linked.count * sizeof(qos::arguments::Library));
	block.library_count = linked.count;
	block.libraries = at;
	block.parent = parent;
	block.group = group;
	if (!qos::randomness::fill(std::span{reinterpret_cast<char *>(block.random), sizeof(block.random)})) {
		memset(block.random, 0, sizeof(block.random));
	}
	at -= sizeof(block);
	memcpy(reinterpret_cast<void *>(at), &block, sizeof(block));
	const auto block_address = at;
#if defined(__x86_64__)
	// as after a call: the return address 8 above a 16-byte boundary (the
	// ABI's alignment); usermode's entry puts the parameter into RDI too
	at = (at - sizeof(std::uintptr_t)) & ~std::uintptr_t{15};
	poke<std::uintptr_t>(at, block_address);	// _start's parameter
	at -= sizeof(std::uintptr_t);
	poke<std::uintptr_t>(at, 0);			// its "return address"
#else
	at -= 4;
	poke<std::uint32_t>(at, block_address);	// _start's parameter
	at -= 4;
	poke<std::uint32_t>(at, 0);			// its "return address"
#endif
	stack_top = at;
}

// Everything except creating the space; runs with the program's space active
bool load_into(const Files &files, const std::string_view path, const std::uint32_t size,
	const elf::ProgramHeader *headers, const elf::Header &header, const std::uintptr_t stack_end,
	linker::Linked &linked, Failure &failure)
{
	for (std::uint32_t i = 0; i < header.phnum; ++i) {
		const auto &segment = headers[i];
		if (segment.type != elf::PT_LOAD || segment.memsz == 0) {
			continue;
		}
		const std::uint64_t end = std::uint64_t{segment.vaddr} + segment.memsz;
		if (segment.filesz > segment.memsz
			|| std::uint64_t{segment.offset} + segment.filesz > size
			|| !in_user_range(segment.vaddr, end)
			|| (segment.vaddr < HEAP_END && end > HEAP_START)	// in the heap area
			|| (segment.vaddr < THREAD_STACKS_END && end > THREAD_STACKS_START)	// in the threads' stacks
			|| (segment.vaddr < LIBRARY_END && end > LIBRARY_START)	// in the libraries' area
			|| !map_user_pages(segment.vaddr, end, execute_flags(segment))) {
			return false;
		}
		// straight into its pages (mapped writable until the end of the load)
		if (segment.filesz > 0 && !files.read(path, segment.offset,
			    std::span<char>{reinterpret_cast<char *>(segment.vaddr), segment.filesz})) {
			failure.read_failed = true;
			return false;
		}
	}

	// the libraries, and the imports, which are written into the GOT, in a
	// read-only segment
	if (!linker::link(files, headers, header.phnum, linked, failure)) {
		return false;
	}

	// only now drop write access: the copies and imports above needed it
	for (std::uint32_t i = 0; i < header.phnum; ++i) {
		const auto &segment = headers[i];
		if (segment.type == elf::PT_LOAD && (segment.flags & elf::PF_W) == 0) {
			make_user_read_only(segment.vaddr, std::uint64_t{segment.vaddr} + segment.memsz);
		}
	}

	// after the segments: one that covers TRAMPOLINES makes this fail
	return map_user_pages(stack_end - STACK_PAGES * paging::PAGE_SIZE, stack_end, paging::NO_EXECUTE)
		&& symbols::map_trampolines();
}

Program *&running_here()
{
	return cpu::here().running_program;
}

// The running program with that number (0: the one running here);
// running_lock held
Program *running_program(const std::uint32_t number)
{
	if (number == 0) {
		return running_here();
	}
	for (std::uint32_t i = 0; i < cpu::count(); ++i) {
		auto *program = cpu::get(i).running_program;
		if (program != nullptr && program->number == number) {
			return program;
		}
	}
	return nullptr;
}

limits::Limit &limit_of(limits::Limits &limits, const limits::Resource resource)
{
	switch (resource) {
	case limits::CPU:
		return limits.cpu;
	case limits::FILE_SIZE:
		return limits.file_size;
	case limits::DATA:
		return limits.data;
	case limits::STACK:
		return limits.stack;
	case limits::CORE:
		return limits.core;
	case limits::OPEN_FILES:
		return limits.open_files;
	case limits::PROGRAMS:
		return limits.programs;
	case limits::THREADS:
		return limits.threads;
	default:
		return limits.address_space;
	}
}

// The share of core's counted program since it began there
std::uint64_t share_since(const cpu::Cpu &core)
{
	return (cpu::read_tsc() - core.counted_since) - (cpu::halted_cycles(core.number) - core.halted_then);
}

// Accounting where the running program changes on this core (running_lock
// held): the one leaving gets its share, the one coming starts counting
void stop_counting(Program *program)
{
	auto &core = cpu::here();
	if (program != nullptr && program->usage != nullptr && core.counted_program == program) {
		program->usage->cycles += share_since(core);
	}
	core.counted_program = nullptr;
}

void start_counting(Program *program)
{
	auto &core = cpu::here();
	core.counted_program = program;
	core.halted_then = cpu::halted_cycles(core.number);
	core.counted_since = cpu::read_tsc();
}

// Whether the running program may change count pages from address: all from
// map_pages (nothing QKernel mapped for it, or for itself), and no other
// thread of it on another core, whose TLB would keep them as they are
bool may_change_pages(const std::uintptr_t address, const std::uint32_t count)
{
	const auto *program = running_here();
	if (program == nullptr || threads::has_threads(*program) || !is_room_for_pages(address, count)) {
		return false;
	}
	const auto end = address + count * paging::PAGE_SIZE;
	for (std::uintptr_t page = address; page < end; page += paging::PAGE_SIZE) {
		if (!paging::has_flags(page, paging::USER | paging::BY_PROGRAM)) {
			return false;
		}
	}
	return true;
}

// Run program in ring 3 from entry, with GS and its base thread_data
std::uint32_t run_with(Program &program, const std::uintptr_t entry, const std::uintptr_t user_stack_top,
	const usermode::ThreadData thread_data)
{
	{
		const SpinLock::Hold hold{running_lock};
		running_here() = &program;
		start_counting(&program);
	}
	const auto code = usermode::run(program.space, entry, user_stack_top, thread_data);
	const SpinLock::Hold hold{running_lock};
	stop_counting(running_here());
	running_here() = nullptr;
	return code;
}

} // namespace qos::program::detail

using namespace qos::program::detail;

namespace qos::program {

QOS_CALL bool load(const Files &files, const std::string_view path, const std::span<const std::string_view> arguments,
	const std::uint32_t parent, const std::uint32_t group, Program &program, Failure &failure)
{
	failure.import.length = 0;
	failure.library.length = 0;
	failure.read_failed = false;
	failure.identity = Identity::QOS;
	failure.arguments_too_big = arguments.size() > qos::arguments::MAX_COUNT
		|| arguments_size(path, arguments, 0) > qos::arguments::MAX_BYTES;
	std::uint32_t size;
	if (failure.arguments_too_big || !files.size(path, size) || size < sizeof(elf::Header)) {
		return false;
	}
	elf::Header header;
	if (!files.read(path, 0, std::span<char>{reinterpret_cast<char *>(&header), sizeof(header)})) {
		failure.read_failed = true;
		return false;
	}
	if (elf::is_for_other_processor(header)) {
		failure.identity = Identity::OTHER_PROCESSOR;
		return false;
	}
	// Linux's programs are mostly position-independent (type DYN)
	if ((!valid_header(header, size) && !elf::check_header(header, size, elf::TYPE_DYN))
		|| header.phnum > MAX_PROGRAM_HEADERS) {
		return false;
	}
	elf::ProgramHeader headers[MAX_PROGRAM_HEADERS];
	if (!files.read(path, header.phoff, std::span<char>{reinterpret_cast<char *>(headers), header.phnum * sizeof(elf::ProgramHeader)})) {
		failure.read_failed = true;
		return false;
	}
	failure.identity = identify(files, path, header, {headers, header.phnum}, failure.read_failed);
	if (failure.identity != Identity::QOS || failure.read_failed || header.type != elf::TYPE_EXEC) {
		return false;
	}

	const auto space = paging::create_space();
	if (space == 0) {
		return false;
	}
	const auto previous = paging::active_space();
	paging::activate(space);
	// at random (address space layout randomisation; all at STACK_TOP and
	// HEAP_START if the generator was never seeded): the stack's end, whole
	// pages down within its room (RLIMIT_STACK's maximum less what is
	// mapped), the first argument 16-byte steps below that, the heap's start
	const auto stack_end = STACK_TOP - randomness::below(STACK_SHIFT_PAGES + 1) * paging::PAGE_SIZE;
	std::uintptr_t stack_top = stack_end - randomness::below(paging::PAGE_SIZE / 16) * 16;
	const auto heap_start = HEAP_START + randomness::below(HEAP_SHIFT_PAGES + 1) * paging::PAGE_SIZE;
	linker::Linked linked;
	linked.count = 0;	// set by link(): what the program holds
	bool loaded = load_into(files, path, size, headers, header, stack_end, linked, failure);
	if (loaded && arguments_size(path, arguments, linked.count) > qos::arguments::MAX_BYTES) {
		failure.arguments_too_big = true;
		loaded = false;
	}
	if (loaded) {
		write_arguments(path, arguments, parent, group, linked, stack_top);
	}
	paging::activate(previous);
	if (!loaded) {
		paging::destroy_space(space);
		linker::release(linked.places, linked.count);
		return false;
	}

	program = Program{space, header.entry, stack_top, heap_start, ++last_number};
	program.heap_start = heap_start;
	program.parent = parent;
	program.group = group;
	program.library_count = linked.count;
	memcpy(program.libraries, linked.places, linked.count);
	return true;
}

QOS_CALL NotCopied copy(const Program &original, const std::uintptr_t entry, const std::uintptr_t stack, Program &copy)
{
	if (threads::has_threads(original)) {
		return NotCopied::HAS_THREADS;
	}
	limits::Limits limits;
	{
		const SpinLock::Hold hold{running_lock};	// another program may set them
		limits = original.limits;
	}
	constexpr std::uint32_t TABLES = paging::USER_END / paging::TABLE_COVERS + paging::DIRECTORIES + 1;	// at most
	const auto pages = paging::count_user_pages();
	if (pages.own > frames::free_count() || frames::free_count() - pages.own < TABLES || frames::free_low_count() < TABLES
		|| original.heap_end - original.heap_start > limits.data.current
		|| std::uint64_t{pages.own + pages.shared} * paging::PAGE_SIZE > limits.address_space.current) {
		return NotCopied::NO_MEMORY;
	}
	const auto space = paging::create_space();
	if (space == 0) {
		return NotCopied::NO_MEMORY;
	}
	if (!paging::copy_user_pages(space) || !shared_pages::copy(original.number, last_number + 1)) {
		paging::destroy_space(space);	// leaves the shared blocks' frames: SHARED
		return NotCopied::NO_MEMORY;
	}
	linker::retain(original.libraries, original.library_count);
	copy = original;
	copy.space = space;
	copy.entry = entry;
	copy.stack_top = stack;
	copy.number = ++last_number;
	copy.parent = original.number;
	copy.limits = limits;
	copy.is_ending = 0;
	copy.usage = nullptr;
	copy.threads_ended = nullptr;
	return NotCopied::COPIED;
}

QOS_CALL bool map_user_pages(const std::uintptr_t start, const std::uint64_t end, const std::uint32_t flags)
{
	for (std::uintptr_t page = start & ~std::uintptr_t{paging::PAGE_SIZE - 1}; page < end; page += paging::PAGE_SIZE) {
		if (paging::is_mapped(page)) {
			continue;
		}
		const auto frame = frames::allocate();
		if (frame == frames::Frame::NONE || !paging::map(page, frame, paging::USER | paging::WRITABLE | flags)) {
			if (frame != frames::Frame::NONE) {
				frames::free(frame);
			}
			return false;
		}
		memset(reinterpret_cast<void *>(page), 0, paging::PAGE_SIZE);
	}
	return true;
}

QOS_CALL void make_user_read_only(const std::uintptr_t start, const std::uint64_t end)
{
	for (std::uintptr_t page = start & ~std::uintptr_t{paging::PAGE_SIZE - 1}; page < end; page += paging::PAGE_SIZE) {
		paging::make_read_only(page);
	}
}

QOS_CALL const Program *current()
{
	return running_here();
}

QOS_CALL Program *caller()
{
	return running_here();
}

QOS_CALL Program *act_for(Program *const program)
{
	const SpinLock::Hold hold{running_lock};
	auto &slot = running_here();
	auto *const old = slot;
	slot = program;
	return old;
}

QOS_CALL Program *swap_running(Program *const program)
{
	const SpinLock::Hold hold{running_lock};
	auto &slot = running_here();
	auto *const old = slot;
	stop_counting(old);
	slot = program;
	start_counting(program);
	return old;
}

QOS_CALL std::uint64_t cycles_of(const Program &program)
{
	const SpinLock::Hold hold{running_lock};
	if (program.usage == nullptr) {
		return 0;
	}
	auto total = program.usage->cycles;
	for (std::uint32_t i = 0; i < cpu::count(); ++i) {
		const auto &core = cpu::get(i);
		if (core.counted_program == &program) {
			total += share_since(core);
		}
	}
	return total;
}

QOS_CALL std::uint32_t run(Program &program)
{
	return run_with(program, program.entry, program.stack_top, program.thread_data);
}

QOS_CALL std::uint32_t run_from(Program &program, const std::uintptr_t entry, const std::uintptr_t user_stack_top,
	const std::uintptr_t thread_base)
{
	const auto thread_data = thread_base == 0 ? usermode::NO_THREAD_DATA
		: usermode::ThreadData{gdt::THREAD_DATA | gdt::RPL_USER, static_cast<std::uint32_t>(thread_base)};
	return run_with(program, entry, user_stack_top, thread_data);
}

QOS_CALL limits::Result limit(const std::uint32_t number, const limits::Resource resource,
	const limits::Limit *new_limit, limits::Limit &old_limit)
{
	if (resource >= limits::RESOURCE_COUNT) {
		return limits::BAD_RESOURCE;
	}
	const SpinLock::Hold hold{running_lock};
	auto *program = running_program(number);
	if (program == nullptr) {
		return limits::NO_SUCH_PROGRAM;
	}
	auto &limit = limit_of(program->limits, resource);
	old_limit = limit;
	if (new_limit == nullptr) {
		return limits::OK;
	}
	if (new_limit->current > new_limit->maximum) {
		return limits::BAD_LIMIT;
	}
	if (new_limit->maximum > limit.maximum) {
		return limits::NOT_ALLOWED;
	}
	limit = *new_limit;
	return limits::OK;
}

// Carried out on the boot processor for the program (act_for), with its
// space active there; the program waits in the call on its AP meanwhile,
// so nothing else changes the space (qos/kernel/paging.h); frames has its
// own lock.
QOS_CALL std::uintptr_t grow_heap(const std::uint32_t pages)
{
	auto *program = running_here();
	if (program == nullptr || pages > frames::free_count()) {	// refused before taking any
		return 0;
	}
	const auto start = program->heap_end;
	const std::uint64_t end = std::uint64_t{start} + std::uint64_t{pages} * paging::PAGE_SIZE;
	std::uint64_t data_limit;
	{
		const SpinLock::Hold hold{running_lock};	// another processor may set it
		data_limit = program->limits.data.current;
	}
	if (end > HEAP_END || end - program->heap_start > data_limit) {
		return 0;
	}
	for (std::uintptr_t page = start; page < end; page += paging::PAGE_SIZE) {
		const auto frame = frames::allocate();
		if (frame == frames::Frame::NONE || !paging::map(page, frame, paging::USER | paging::WRITABLE | paging::NO_EXECUTE)) {
			if (frame != frames::Frame::NONE) {
				frames::free(frame);
			}
			unmap_and_free(start, page);
			return 0;
		}
		memset(reinterpret_cast<void *>(page), 0, paging::PAGE_SIZE);
	}
	program->heap_end = static_cast<std::uintptr_t>(end);
	return start;
}

QOS_CALL bool map_pages(const std::uintptr_t address, const std::uint32_t count)
{
	if (running_here() == nullptr || !is_room_for_pages(address, count) || count > frames::free_count()) {
		return false;
	}
	const auto end = address + count * paging::PAGE_SIZE;
	for (std::uintptr_t page = address; page < end; page += paging::PAGE_SIZE) {
		if (paging::is_mapped(page)) {
			return false;
		}
	}
	if (!map_user_pages(address, end, paging::NO_EXECUTE | paging::BY_PROGRAM)) {
		unmap_and_free(address, end);
		return false;
	}
	return true;
}

QOS_CALL shared_pages::Mapped map_shared_pages(const std::uintptr_t address, const std::uint32_t count,
	const std::uint32_t token)
{
	const auto *program = running_here();
	if (program == nullptr || !is_room_for_pages(address, count)) {
		return shared_pages::Mapped::REFUSED;
	}
	return shared_pages::map(program->number, address, count, token);
}

QOS_CALL bool protect_pages(const std::uintptr_t address, const std::uint32_t count, const syscall::Protection protection)
{
	if (protection > syscall::Protection::EXECUTABLE || !may_change_pages(address, count)
		|| !shared_pages::may_protect(running_here()->number, address, count, protection)) {
		return false;
	}
	const auto end = address + count * paging::PAGE_SIZE;
	const auto flags = paging::USER | paging::BY_PROGRAM
		| (protection == syscall::Protection::WRITABLE ? paging::WRITABLE : 0)
		| (protection == syscall::Protection::EXECUTABLE ? 0 : paging::NO_EXECUTE);
	for (std::uintptr_t page = address; page < end; page += paging::PAGE_SIZE) {
		const auto shared = paging::has_flags(page, paging::SHARED) ? paging::SHARED : 0;
		paging::map(page, paging::frame_at(page), flags | shared);	// its page table exists: can't fail
	}
	return true;
}

QOS_CALL bool unmap_pages(const std::uintptr_t address, const std::uint32_t count)
{
	if (!may_change_pages(address, count)) {
		return false;
	}
	if (shared_pages::has_shared(address, count)) {	// exactly one mapping of a shared block, or nothing
		return shared_pages::unmap(running_here()->number, address, count);
	}
	unmap_and_free(address, address + count * paging::PAGE_SIZE);
	return true;
}

QOS_CALL std::uintptr_t allocate_thread_stack(const std::uint32_t size)
{
	auto *program = running_here();
	if (program == nullptr || size == 0 || size > MAX_THREAD_STACK) {
		return 0;
	}
	// a free slot at random (address space layout randomisation)
	std::uint32_t free_slots = 0;	// (std::popcount needs libgcc's __popcountdi2)
	for (std::uint32_t slot = 0; slot < THREAD_STACK_SLOTS; ++slot) {
		free_slots += (program->thread_stacks & (std::uint64_t{1} << slot)) == 0 ? 1 : 0;
	}
	if (free_slots == 0) {
		return 0;
	}
	auto skip = randomness::below(free_slots);
	std::uint32_t slot = 0;
	while ((program->thread_stacks & (std::uint64_t{1} << slot)) != 0 || skip-- != 0) {
		++slot;
	}
	const auto top = THREAD_STACKS_START + (slot + 1) * THREAD_STACK_SLOT;
	const auto bottom = top - ((size + paging::PAGE_SIZE - 1) & ~(paging::PAGE_SIZE - 1));
	std::uint32_t missing = 0;	// refused before taking any, as grow_heap does
	for (auto page = bottom; page < top; page += paging::PAGE_SIZE) {
		missing += paging::is_mapped(page) ? 0 : 1;
	}
	if (missing > frames::free_count() || !map_user_pages(bottom, top, paging::NO_EXECUTE)) {
		return 0;	// what was mapped stays in the slot, for the next stack there
	}
	program->thread_stacks |= std::uint64_t{1} << slot;
	return top;
}

QOS_CALL bool release_thread_stack(const std::uintptr_t top)
{
	auto *program = running_here();
	if (program == nullptr || top <= THREAD_STACKS_START || top > THREAD_STACKS_END
		|| (top - THREAD_STACKS_START) % THREAD_STACK_SLOT != 0) {
		return false;
	}
	const auto bit = std::uint64_t{1} << ((top - THREAD_STACKS_START) / THREAD_STACK_SLOT - 1);
	if ((program->thread_stacks & bit) == 0) {
		return false;
	}
	program->thread_stacks &= ~bit;
	return true;
}

QOS_CALL void end(const Program &program, const std::uint32_t exit_code)
{
	events::release(program.number);	// its topics, subscriptions and mailbox
	programs::announce_end(program.number, exit_code);
}

QOS_CALL void free_memory(const Program &program)
{
	shared_pages::release(program.number);	// the shared blocks' pages: the last mapping frees them
	paging::destroy_space(program.space);	// not the libraries' SHARED pages:
	linker::release(program.libraries, program.library_count);	// their last user frees them
}

QOS_CALL void unload(const Program &program)
{
	end(program, ::programs::FAILED);
	free_memory(program);
}

} // namespace qos::program
