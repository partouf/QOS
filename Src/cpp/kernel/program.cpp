// Loading and running user programs (see qos/program.h)
#include "qos/program.h"
#include "qos/elf.h"
#include "qos/frames.h"
#include "qos/memory.h"
#include "qos/usermode.h"

#include <cstdint>

// Internal to this file
namespace qos::program::detail {

using paging::PAGE_SIZE;

bool in_user_range(const std::uint64_t start, const std::uint64_t end)
{
	return start >= paging::USER_START && end <= paging::USER_END && start <= end;
}

bool valid_header(const elf::Header &header, const std::uint32_t size)
{
	return memcmp(header.ident, elf::MAGIC, sizeof(elf::MAGIC)) == 0
		&& header.ident[4] == elf::CLASS_32 && header.ident[5] == elf::DATA_LSB
		&& header.type == elf::TYPE_EXEC && header.machine == elf::MACHINE_386
		&& header.phentsize == sizeof(elf::ProgramHeader)
		&& std::uint64_t{header.phoff} + std::uint64_t{header.phnum} * sizeof(elf::ProgramHeader) <= size
		&& in_user_range(header.entry, header.entry + 1ull);
}

// Map zeroed, writable user pages for [start, end) where none are mapped yet
bool map_zeroed(const std::uintptr_t start, const std::uint64_t end)
{
	for (std::uintptr_t page = start & ~(PAGE_SIZE - 1); page < end; page += PAGE_SIZE) {
		std::uintptr_t existing;
		if (paging::translate(page, existing)) {
			continue;
		}
		const auto frame = frames::allocate();
		if (frame == 0 || !paging::map(page, frame, paging::USER | paging::WRITABLE)) {
			if (frame != 0) {
				frames::free(frame);
			}
			return false;
		}
		memset(reinterpret_cast<void *>(page), 0, PAGE_SIZE);
	}
	return true;
}

// Make the mapped pages of [start, end) read-only for everyone
void make_read_only(const std::uintptr_t start, const std::uint64_t end)
{
	for (std::uintptr_t page = start & ~(PAGE_SIZE - 1); page < end; page += PAGE_SIZE) {
		std::uintptr_t frame;
		if (paging::translate(page, frame)) {
			paging::map(page, frame, paging::USER);
		}
	}
}

// Everything except creating the space; runs with the program's space active
bool load_into(const std::uint8_t *image, const std::uint32_t size, const elf::Header &header)
{
	const auto *headers = reinterpret_cast<const elf::ProgramHeader *>(image + header.phoff);

	for (std::uint32_t i = 0; i < header.phnum; ++i) {
		const auto &segment = headers[i];
		if (segment.type != elf::PT_LOAD || segment.memsz == 0) {
			continue;
		}
		const std::uint64_t end = std::uint64_t{segment.vaddr} + segment.memsz;
		if (segment.filesz > segment.memsz
			|| std::uint64_t{segment.offset} + segment.filesz > size
			|| !in_user_range(segment.vaddr, end)
			|| !map_zeroed(segment.vaddr, end)) {
			return false;
		}
		memcpy(reinterpret_cast<void *>(segment.vaddr), image + segment.offset, segment.filesz);
	}

	// only now drop write access: the copies above needed it
	for (std::uint32_t i = 0; i < header.phnum; ++i) {
		const auto &segment = headers[i];
		if (segment.type == elf::PT_LOAD && (segment.flags & elf::PF_W) == 0) {
			make_read_only(segment.vaddr, std::uint64_t{segment.vaddr} + segment.memsz);
		}
	}

	return map_zeroed(STACK_TOP - STACK_PAGES * PAGE_SIZE, STACK_TOP);
}

} // namespace qos::program::detail

using namespace qos::program::detail;

namespace qos::program {

QOS_CALL bool load(const void *image, const std::uint32_t size, Program &program)
{
	if (size < sizeof(elf::Header)) {
		return false;
	}
	const auto &header = *static_cast<const elf::Header *>(image);
	if (!valid_header(header, size)) {
		return false;
	}

	const auto space = paging::create_space();
	if (space == 0) {
		return false;
	}
	const auto previous = paging::active_space();
	paging::activate(space);
	const bool loaded = load_into(static_cast<const std::uint8_t *>(image), size, header);
	paging::activate(previous);
	if (!loaded) {
		paging::destroy_space(space);
		return false;
	}

	program = Program{space, header.entry, STACK_TOP};
	return true;
}

QOS_CALL std::uint32_t run(const Program &program)
{
	return usermode::run(program.space, program.entry, program.stack_top);
}

QOS_CALL void unload(const Program &program)
{
	paging::destroy_space(program.space);
}

} // namespace qos::program
