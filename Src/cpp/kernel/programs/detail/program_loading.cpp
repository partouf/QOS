// Loading a program (see program_loading.h)
#include "program_loading.h"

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

namespace qos::program::detail {

bool in_user_range(const std::uint64_t start, const std::uint64_t end)
{
#if defined(__x86_64__)
	if (start >= paging::HIGH_USER_START) {	// a far program (program.cpp, is_far)
		return end <= paging::HIGH_USER_END && start <= end;
	}
#endif
	return start >= paging::USER_START && end <= paging::USER_END && start <= end;
}

std::uintptr_t image_end(const elf::ProgramHeader *const headers, const std::uint32_t count)
{
	std::uint64_t end = 0;
	for (std::uint32_t i = 0; i < count; ++i) {
		const std::uint64_t segment_end = std::uint64_t{headers[i].vaddr} + headers[i].memsz;
		if (headers[i].type == elf::PT_LOAD && headers[i].memsz != 0 && segment_end > end) {
			end = segment_end;
		}
	}
	return static_cast<std::uintptr_t>((end + paging::PAGE_SIZE - 1) & ~std::uint64_t{paging::PAGE_SIZE - 1});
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
	const std::uint32_t parent, const std::uint32_t clearance, const linker::Linked *linked, std::uintptr_t &stack_top)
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
	const auto library_count = linked != nullptr ? linked->count : 0;
	at -= library_count * sizeof(qos::arguments::Library);
	if (library_count != 0) {
		memcpy(reinterpret_cast<void *>(at), linked->libraries, library_count * sizeof(qos::arguments::Library));
	}
	block.library_count = library_count;
	block.libraries = at;
	block.parent = parent;
	block.clearance = clearance;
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
	linker::Linked *&linked, Failure &failure)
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
	if (!linker::link(files, path, headers, header.phnum, linked, failure)) {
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

} // namespace qos::program::detail
