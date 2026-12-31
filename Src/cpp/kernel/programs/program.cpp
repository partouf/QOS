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
#include "qos/kernel/writable_code.h"

#include <cstdint>
#include <span>
#include "detail/program_loading.h"

namespace qos::program::detail {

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

// Whether program's heap lies above 4GB, after its image there (load())
bool is_far(const Program &program)
{
	return program.heap_start >= HEAP_END;
}

// Whether count pages from address, a page's, lie where program may map
// its own (map_pages): below the heap area (for a far program, whose heap
// is above 4GB, all of the low range below the threads' stacks), or
// (64-bit) above 4GB, outside its heap's area
bool is_room_for_pages(const Program &program, const std::uintptr_t address, const std::uint32_t count)
{
	const auto is_in = [address, count](const std::uintptr_t start, const std::uintptr_t end) {
		return address >= start && address < end && count <= (end - address) / paging::PAGE_SIZE;
	};
	const auto low_end = is_far(program) ? THREAD_STACKS_START : HEAP_START;
#if defined(__x86_64__)
	const std::uint64_t end = std::uint64_t{address} + std::uint64_t{count} * paging::PAGE_SIZE;
	const bool is_in_heap_area = address < program.heap_limit && end > program.heap_start;
	const bool is_placed = is_in(paging::USER_START, low_end)
		|| (is_in(paging::HIGH_USER_START, paging::HIGH_USER_END) && !is_in_heap_area);
#else
	const bool is_placed = is_in(paging::USER_START, low_end);
#endif
	return address % paging::PAGE_SIZE == 0 && count != 0 && is_placed;
}


Program *&running_here()
{
	return cpu::here().running_program;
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
	static_assert(USAGE_PROCESSORS >= cpu::APIC_IDS);
	auto &core = cpu::here();
	if (program != nullptr && program->usage != nullptr) {
		program->usage->processors[core.number / 8] |= static_cast<std::uint8_t>(1u << (core.number % 8));
	}
	core.counted_program = program;
	core.halted_then = cpu::halted_cycles(core.number);
	core.counted_since = cpu::read_tsc();
}

// Whether the running program may change count pages from address: all from
// map_pages (nothing QKernel mapped for it, or for itself), and no other
// thread of it on another core, whose TLB would keep them as they are.
// may_be_missing: also writable code not touched yet
bool may_change_pages(const std::uintptr_t address, const std::uint32_t count, const bool may_be_missing = false)
{
	const auto *program = running_here();
	if (program == nullptr || threads::has_threads(*program) || !is_room_for_pages(*program, address, count)) {
		return false;
	}
	const auto end = address + std::uintptr_t{count} * paging::PAGE_SIZE;
	for (std::uintptr_t page = address; page < end; page += paging::PAGE_SIZE) {
		if (!paging::has_flags(page, paging::USER | paging::BY_PROGRAM)
			&& !(may_be_missing && !paging::is_mapped(page) && writable_code::covers(program->number, page))) {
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

namespace qos::program {

bool Files::is_checked(const std::string_view) const
{
	return false;
}

bool Files::may_share_unchecked(const std::string_view) const
{
	return true;
}

bool Files::has_refused() const
{
	return false;
}

bool Files::allows_writable_code() const
{
	return false;
}

QOS_CALL bool load(const Files &files, const std::string_view path, const std::span<const std::string_view> arguments,
	const std::uint32_t parent, const std::uint32_t clearance, Program &program, Failure &failure)
{
	failure.import.length = 0;
	failure.library.length = 0;
	failure.read_failed = false;
	failure.identity = Identity::QOS;
	failure.arguments_too_big = arguments.size() > qos::arguments::MAX_COUNT
		|| detail::arguments_size(path, arguments, 0) > qos::arguments::MAX_BYTES;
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
	if ((!detail::valid_header(header, size) && !elf::check_header(header, size, elf::TYPE_DYN))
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
	// (a program whose image is above 4GB, 64-bit: bin/linux, has its heap
	// right after it, so that the low range is free for what it maps itself)
	const auto image_end = detail::image_end(headers, header.phnum);
	const auto heap_base = image_end > paging::USER_END ? image_end : HEAP_START;
	const auto heap_start = heap_base + randomness::below(HEAP_SHIFT_PAGES + 1) * paging::PAGE_SIZE;
	linker::Linked *linked = nullptr;	// set by link(): what the program holds
	bool loaded = detail::load_into(files, path, size, headers, header, stack_end, linked, failure);
	if (loaded && detail::arguments_size(path, arguments, linked != nullptr ? linked->count : 0) > qos::arguments::MAX_BYTES) {
		failure.arguments_too_big = true;
		loaded = false;
	}
	if (loaded) {
		detail::write_arguments(path, arguments, parent, clearance, linked, stack_top);
	}
	paging::activate(previous);
	if (!loaded) {
		paging::destroy_space(space);
		linker::release(linked);
		return false;
	}

	program = Program{space, header.entry, stack_top, heap_start, ++detail::last_number};
	program.heap_start = heap_start;
	program.heap_limit = heap_base == HEAP_START ? HEAP_END : heap_start + (HEAP_END - HEAP_START);
	program.parent = parent;
	program.clearance = clearance;
	program.libraries = linked;
	return true;
}

QOS_CALL NotCopied copy(const Program &original, const std::uintptr_t entry, const std::uintptr_t stack, Program &copy)
{
	limits::Limits limits;
	{
		const SpinLock::Hold hold{detail::running_lock};	// another program may set them
		limits = original.limits;
	}
	constexpr std::uint32_t TABLES = paging::USER_END / paging::TABLE_COVERS + paging::DIRECTORIES + 1;	// at most
	const auto pages = paging::count_user_pages();
	if (pages.own > frames::free_count() || frames::free_count() - pages.own < TABLES || frames::free_low_count() < TABLES
		|| original.heap_end - original.heap_start > limits.data.current
		|| std::uint64_t{pages.own + pages.shared} * paging::PAGE_SIZE > limits.address_space.current) {
		return NotCopied::NO_MEMORY;
	}
	linker::Linked *libraries;	// the copy's own
	if (!linker::retain(original.libraries, libraries)) {
		return NotCopied::NO_MEMORY;
	}
	const auto space = paging::create_space();
	if (space == 0) {
		linker::release(libraries);
		return NotCopied::NO_MEMORY;
	}
	const auto number = detail::last_number + 1;
	if (!paging::copy_user_pages(space, original.may_write_code) || !writable_code::copy(original.number, number)
		|| !shared_pages::copy(original.number, number)) {
		writable_code::release(number);
		paging::destroy_space(space);	// leaves the shared blocks' frames: SHARED
		linker::release(libraries);
		return NotCopied::NO_MEMORY;
	}
	copy = original;
	copy.user = users::retain(original.user);
	copy.libraries = libraries;
	copy.space = space;
	copy.entry = entry;
	copy.stack_top = stack;
	copy.number = ++detail::last_number;
	copy.parent = original.number;
	copy.limits = limits;
	copy.is_ending = 0;
	copy.usage = nullptr;
	copy.threads_ended = nullptr;
	// Only the calling thread goes on in the copy, as with POSIX's fork (the
	// others' memory is copied as it was, what they were doing isn't): of
	// the threads' stack slots it keeps only its own, if its stack is in
	// one; the others' pages stay, free for new stacks
	copy.thread_stacks = 0;
	if (stack > THREAD_STACKS_START && stack <= THREAD_STACKS_END) {
		const auto bit = std::uint64_t{1} << ((stack - 1 - THREAD_STACKS_START) / THREAD_STACK_SLOT);
		copy.thread_stacks = original.thread_stacks & bit;
	}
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
	return detail::running_here();
}

QOS_CALL Program *caller()
{
	return detail::running_here();
}

QOS_CALL Program *act_for(Program *const program)
{
	const SpinLock::Hold hold{detail::running_lock};
	auto &slot = detail::running_here();
	auto *const old = slot;
	slot = program;
	return old;
}

QOS_CALL Program *swap_running(Program *const program)
{
	const SpinLock::Hold hold{detail::running_lock};
	auto &slot = detail::running_here();
	auto *const old = slot;
	detail::stop_counting(old);
	slot = program;
	detail::start_counting(program);
	return old;
}

QOS_CALL bool has_run_on(const Program &program, const std::uint32_t cpu)
{
	const SpinLock::Hold hold{detail::running_lock};
	return program.usage != nullptr && cpu < USAGE_PROCESSORS && (program.usage->processors[cpu / 8] & (1u << (cpu % 8))) != 0;
}

QOS_CALL std::uint64_t cycles_of(const Program &program)
{
	const SpinLock::Hold hold{detail::running_lock};
	if (program.usage == nullptr) {
		return 0;
	}
	auto total = program.usage->cycles;
	for (std::uint32_t i = 0; i < cpu::count(); ++i) {
		const auto &core = cpu::get(i);
		if (core.counted_program == &program) {
			total += detail::share_since(core);
		}
	}
	return total;
}

QOS_CALL std::uint32_t run(Program &program)
{
	return detail::run_with(program, program.entry, program.stack_top, program.thread_data);
}

QOS_CALL std::uint32_t run_from(Program &program, const std::uintptr_t entry, const std::uintptr_t user_stack_top,
	const std::uintptr_t thread_base)
{
	const auto thread_data = thread_base == 0 ? usermode::NO_THREAD_DATA
		: usermode::ThreadData{gdt::THREAD_DATA | gdt::RPL_USER, thread_base};
	return detail::run_with(program, entry, user_stack_top, thread_data);
}

QOS_CALL limits::Result limit(Program *const program, const limits::Resource resource,
	const limits::Limit *new_limit, limits::Limit &old_limit)
{
	if (resource >= limits::RESOURCE_COUNT) {
		return limits::BAD_RESOURCE;
	}
	if (program == nullptr) {
		return limits::NO_SUCH_PROGRAM;
	}
	const SpinLock::Hold hold{detail::running_lock};
	auto &limit = detail::limit_of(program->limits, resource);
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
	auto *program = detail::running_here();
	if (program == nullptr || pages > frames::free_count()) {	// refused before taking any
		return 0;
	}
	const auto start = program->heap_end;
	const std::uint64_t end = std::uint64_t{start} + std::uint64_t{pages} * paging::PAGE_SIZE;
	std::uint64_t data_limit;
	{
		const SpinLock::Hold hold{detail::running_lock};	// another processor may set it
		data_limit = program->limits.data.current;
	}
	const std::uint64_t held = std::uint64_t{shared_pages::held_pages(program->number)} * paging::PAGE_SIZE;
	if (end > program->heap_limit || end - program->heap_start + held > data_limit) {
		return 0;
	}
	for (std::uintptr_t page = start; page < end; page += paging::PAGE_SIZE) {
		const auto frame = frames::allocate();
		if (frame == frames::Frame::NONE || !paging::map(page, frame, paging::USER | paging::WRITABLE | paging::NO_EXECUTE)) {
			if (frame != frames::Frame::NONE) {
				frames::free(frame);
			}
			detail::unmap_and_free(start, page);
			return 0;
		}
		memset(reinterpret_cast<void *>(page), 0, paging::PAGE_SIZE);
	}
	program->heap_end = static_cast<std::uintptr_t>(end);
	return start;
}

QOS_CALL std::uint64_t data_room(const Program &program)
{
	std::uint64_t data_limit;
	{
		const SpinLock::Hold hold{detail::running_lock};	// another processor may set it
		data_limit = program.limits.data.current;
	}
	const std::uint64_t heap = program.heap_end - program.heap_start;
	return data_limit > heap ? data_limit - heap : 0;
}

QOS_CALL bool map_pages(const std::uintptr_t address, const std::uint32_t count)
{
	const auto *program = detail::running_here();
	if (program == nullptr || !detail::is_room_for_pages(*program, address, count) || count > frames::free_count()) {
		return false;
	}
	const auto end = address + std::uintptr_t{count} * paging::PAGE_SIZE;
	for (std::uintptr_t page = address; page < end; page += paging::PAGE_SIZE) {
		if (paging::is_mapped(page)) {
			return false;
		}
	}
	if (!map_user_pages(address, end, paging::NO_EXECUTE | paging::BY_PROGRAM)) {
		detail::unmap_and_free(address, end);
		return false;
	}
	return true;
}

QOS_CALL shared_pages::Mapped map_shared_pages(const std::uintptr_t address, const std::uint32_t count,
	const std::uint32_t token)
{
	const auto *program = detail::running_here();
	if (program == nullptr || !detail::is_room_for_pages(*program, address, count)) {
		return shared_pages::Mapped::REFUSED;
	}
	return shared_pages::map(program->number, address, count, token);
}

QOS_CALL bool protect_pages(const std::uintptr_t address, const std::uint32_t count, const syscall::Protection protection)
{
	if (protection == syscall::Protection::WRITABLE_CODE) {
		const auto *const program = detail::running_here();
		return program != nullptr && detail::is_room_for_pages(*program, address, count)
			&& writable_code::allow(*program, address, count);
	}
	if (protection > syscall::Protection::EXECUTABLE || !detail::may_change_pages(address, count)
		|| !shared_pages::may_protect(detail::running_here()->number, address, count, protection)) {
		return false;
	}
	const auto end = address + std::uintptr_t{count} * paging::PAGE_SIZE;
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
	if (!detail::may_change_pages(address, count, true)) {
		return false;
	}
	if (shared_pages::has_shared(address, count)) {	// exactly one mapping of a shared block, or nothing
		return shared_pages::unmap(detail::running_here()->number, address, count);
	}
	const auto end = address + std::uintptr_t{count} * paging::PAGE_SIZE;
	detail::unmap_and_free(address, end);
	writable_code::forget(detail::running_here()->number, address, end);
	return true;
}

QOS_CALL std::uintptr_t allocate_thread_stack(const std::uint32_t size)
{
	auto *program = detail::running_here();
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
	auto *program = detail::running_here();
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
	writable_code::release(program.number);
	shared_pages::release(program.number);	// the shared blocks' pages: the last mapping frees them
	paging::destroy_space(program.space);	// not the libraries' SHARED pages:
	linker::release(program.libraries);	// their last user frees them
	users::release(program.user);
}

QOS_CALL void unload(const Program &program)
{
	end(program, ::programs::FAILED);
	free_memory(program);
}

} // namespace qos::program

