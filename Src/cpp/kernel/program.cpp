// Loading and running user programs (see qos/kernel/program.h)
#include "qos/kernel/program.h"
#include "qos/abi/arguments.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/elf.h"
#include "qos/kernel/events.h"
#include "qos/kernel/programs.h"
#include "qos/kernel/frames.h"
#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/string.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/usermode.h"

#include <cstdint>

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

// Map zeroed, writable user pages for [start, end) where none are mapped
// yet; flags adds paging::NO_EXECUTE or not
bool map_zeroed(const std::uintptr_t start, const std::uint64_t end, const std::uint32_t flags)
{
	for (std::uintptr_t page = start & ~(paging::PAGE_SIZE - 1); page < end; page += paging::PAGE_SIZE) {
		std::uintptr_t existing;
		if (paging::translate(page, existing)) {
			continue;
		}
		const auto frame = frames::allocate();
		if (frame == 0 || !paging::map(page, frame, paging::USER | paging::WRITABLE | flags)) {
			if (frame != 0) {
				frames::free(frame);
			}
			return false;
		}
		memset(reinterpret_cast<void *>(page), 0, paging::PAGE_SIZE);
	}
	return true;
}

// Make the mapped pages of [start, end) read-only for everyone
void make_read_only(const std::uintptr_t start, const std::uint64_t end)
{
	for (std::uintptr_t page = start & ~(paging::PAGE_SIZE - 1); page < end; page += paging::PAGE_SIZE) {
		paging::make_read_only(page);
	}
}

// Code segments are executable, everything else isn't
std::uint32_t execute_flags(const elf::ProgramHeader &segment)
{
	return (segment.flags & elf::PF_X) != 0 ? 0 : paging::NO_EXECUTE;
}

// Whether [address, address + length) lies inside one PT_LOAD segment
// (in memory: the program's space is active and its segments are loaded)
bool in_loaded_segment(const elf::ProgramHeader *headers, const std::uint32_t count, const std::uint64_t address,
	const std::uint64_t length)
{
	for (std::uint32_t i = 0; i < count; ++i) {
		const auto &segment = headers[i];
		if (segment.type == elf::PT_LOAD && address >= segment.vaddr
			&& address + length <= std::uint64_t{segment.vaddr} + segment.memsz) {
			return true;
		}
	}
	return false;
}

// What .dynamic says about the imports
struct ImportTables {
	std::uint32_t symbol_table, symbol_size, string_table, string_table_size;
	std::uint32_t relocations, relocations_size, relocation_size;
	std::uint32_t plt_relocations, plt_relocations_size, plt_type;
};

// Bind every relocation of one table: R_386_JUMP_SLOT (a call) and
// R_386_GLOB_DAT (an address taken) of an undefined symbol get the
// address of the symbol's trampoline. Anything else refuses the program.
bool bind_table(const elf::ProgramHeader *headers, const std::uint32_t count, const ImportTables &imports,
	const std::uint32_t table, const std::uint32_t size, Failure &failure)
{
	if (size == 0) {
		return true;
	}
	if (size % sizeof(elf::Relocation) != 0 || !in_loaded_segment(headers, count, table, size)) {
		return false;
	}
	const auto *relocations = reinterpret_cast<const elf::Relocation *>(table);
	for (std::uint32_t i = 0; i < size / sizeof(elf::Relocation); ++i) {
		const auto &relocation = relocations[i];
		const std::uint32_t type = relocation.info & 0xFF;
		const std::uint32_t index = relocation.info >> 8;
		if (type == elf::R_386_NONE) {
			continue;
		}
		if (type != elf::R_386_JUMP_SLOT && type != elf::R_386_GLOB_DAT) {
			return false;
		}
		const std::uint64_t entry = std::uint64_t{imports.symbol_table} + std::uint64_t{index} * sizeof(elf::Symbol);
		if (index == 0 || !in_loaded_segment(headers, count, entry, sizeof(elf::Symbol))) {
			return false;
		}
		const auto &symbol = *reinterpret_cast<const elf::Symbol *>(static_cast<std::uintptr_t>(entry));
		if (symbol.section != elf::SHN_UNDEF || symbol.name >= imports.string_table_size) {
			return false;
		}
		const auto *name = reinterpret_cast<const char *>(imports.string_table + symbol.name);
		const auto room = imports.string_table_size - symbol.name;
		const auto length = qos::strnlen(name, room);
		if (length == room) {
			return false;	// not terminated inside the table
		}
		const auto id = symbols::lookup(std::string_view{name, length});
		if (id == symbols::NONE || symbols::is_modules_only(id)) {	// not for programs
			// copied now: the program's memory goes away with its space
			failure.import.length = length < sizeof(failure.import.name) ? length : sizeof(failure.import.name);
			memcpy(failure.import.name, name, failure.import.length);
			return false;
		}
		if (relocation.offset % 4 != 0
			|| !in_loaded_segment(headers, count, relocation.offset, 4)) {
			return false;
		}
		*reinterpret_cast<std::uint32_t *>(relocation.offset) = symbols::trampoline_address(id);
	}
	return true;
}

// Resolve the program's imports through its PT_DYNAMIC, if it has one.
// Only what binding imports needs is accepted: no .init code (DT_INIT),
// no text relocations, no RELA. DT_INIT_ARRAY / DT_PREINIT_ARRAY are
// fine: the program's _start runs those itself.
bool bind_imports(const elf::ProgramHeader *headers, const std::uint32_t count, Failure &failure)
{
	const elf::ProgramHeader *table = nullptr;
	for (std::uint32_t i = 0; i < count; ++i) {
		if (headers[i].type == elf::PT_DYNAMIC) {
			table = &headers[i];
		}
	}
	if (table == nullptr || table->memsz == 0) {
		return true;	// no imports (user.ld always makes a PT_DYNAMIC, empty without any)
	}
	if (table->memsz % sizeof(elf::Dynamic) != 0 || !in_loaded_segment(headers, count, table->vaddr, table->memsz)) {
		return false;
	}

	ImportTables imports{};
	imports.symbol_size = sizeof(elf::Symbol);
	imports.relocation_size = sizeof(elf::Relocation);
	imports.plt_type = elf::DT_REL;
	const auto *entries = reinterpret_cast<const elf::Dynamic *>(table->vaddr);
	for (std::uint32_t i = 0; i < table->memsz / sizeof(elf::Dynamic) && entries[i].tag != elf::DT_NULL; ++i) {
		const auto value = entries[i].value;
		switch (entries[i].tag) {
		case elf::DT_SYMTAB: imports.symbol_table = value; break;
		case elf::DT_SYMENT: imports.symbol_size = value; break;
		case elf::DT_STRTAB: imports.string_table = value; break;
		case elf::DT_STRSZ: imports.string_table_size = value; break;
		case elf::DT_REL: imports.relocations = value; break;
		case elf::DT_RELSZ: imports.relocations_size = value; break;
		case elf::DT_RELENT: imports.relocation_size = value; break;
		case elf::DT_JMPREL: imports.plt_relocations = value; break;
		case elf::DT_PLTRELSZ: imports.plt_relocations_size = value; break;
		case elf::DT_PLTREL: imports.plt_type = value; break;
		case elf::DT_RELA:
		case elf::DT_TEXTREL:
		case elf::DT_INIT:	// .init code: nothing would run it
			return false;
		default:
			break;	// DT_NEEDED, DT_HASH, DT_FLAGS, DT_INIT_ARRAY (the
				// program's _start runs it), ...: nothing to do
		}
	}
	if (imports.symbol_size != sizeof(elf::Symbol) || imports.relocation_size != sizeof(elf::Relocation)
		|| imports.plt_type != elf::DT_REL || !in_loaded_segment(headers, count, imports.string_table, imports.string_table_size)) {
		return false;
	}
	return bind_table(headers, count, imports, imports.relocations, imports.relocations_size, failure)
		&& bind_table(headers, count, imports, imports.plt_relocations, imports.plt_relocations_size, failure);
}

Program *running[cpu::MAX_CPUS];	// per processor (its number): the program run() is running there, nullptr if none
// Held to change running (its own processor) or to reach a program in it
// from another processor (limit()), and around a program's limits
SpinLock running_lock;
std::uint32_t last_number;	// the number of the program loaded last

// Unmap the pages of [start, end) and free their frames
void unmap_and_free(const std::uintptr_t start, const std::uintptr_t end)
{
	for (std::uintptr_t page = start; page < end; page += paging::PAGE_SIZE) {
		std::uintptr_t frame;
		if (paging::translate(page, frame)) {
			paging::unmap(page);
			frames::free(frame & ~(paging::PAGE_SIZE - 1));
		}
	}
}

// Bytes the name, arguments and their description take on the stack
std::uint64_t arguments_size(const std::string_view name, const std::span<const std::string_view> arguments)
{
	std::uint64_t texts = name.size() + 1;
	for (const auto argument : arguments) {
		texts += argument.size() + 1;
	}
	texts = (texts + 15) & ~std::uint64_t{15};
	return texts + arguments.size() * sizeof(qos::arguments::Argument) + sizeof(qos::arguments::Block) + 8;
}

// Write name and arguments below STACK_TOP (layout: qos/abi/arguments.h);
// stack_top becomes the program's initial ESP. The stack is mapped and the
// program's space active; arguments_size() was checked.
void write_arguments(const std::string_view name, const std::span<const std::string_view> arguments,
	std::uintptr_t &stack_top)
{
	std::uintptr_t at = STACK_TOP;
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
	at -= sizeof(block);
	memcpy(reinterpret_cast<void *>(at), &block, sizeof(block));
	const auto block_address = at;
	at -= 4;
	poke<std::uint32_t>(at, block_address);	// _start's parameter
	at -= 4;
	poke<std::uint32_t>(at, 0);			// its "return address"
	stack_top = at;
}

// Everything except creating the space; runs with the program's space active
bool load_into(const Source &source, const elf::ProgramHeader *headers, const elf::Header &header, Failure &failure)
{
	for (std::uint32_t i = 0; i < header.phnum; ++i) {
		const auto &segment = headers[i];
		if (segment.type != elf::PT_LOAD || segment.memsz == 0) {
			continue;
		}
		const std::uint64_t end = std::uint64_t{segment.vaddr} + segment.memsz;
		if (segment.filesz > segment.memsz
			|| std::uint64_t{segment.offset} + segment.filesz > source.size()
			|| !in_user_range(segment.vaddr, end)
			|| (segment.vaddr < HEAP_END && end > HEAP_START)	// in the heap area
			|| !map_zeroed(segment.vaddr, end, execute_flags(segment))) {
			return false;
		}
		// straight into its pages (mapped writable until the end of the load)
		if (segment.filesz > 0
			&& !source.read(segment.offset, std::span<char>{reinterpret_cast<char *>(segment.vaddr), segment.filesz})) {
			failure.read_failed = true;
			return false;
		}
	}

	// imports are written into the GOT, which is in a read-only segment
	if (!bind_imports(headers, header.phnum, failure)) {
		return false;
	}

	// only now drop write access: the copies and imports above needed it
	for (std::uint32_t i = 0; i < header.phnum; ++i) {
		const auto &segment = headers[i];
		if (segment.type == elf::PT_LOAD && (segment.flags & elf::PF_W) == 0) {
			make_read_only(segment.vaddr, std::uint64_t{segment.vaddr} + segment.memsz);
		}
	}

	// after the segments: one that covers TRAMPOLINES makes this fail
	return map_zeroed(STACK_TOP - STACK_PAGES * paging::PAGE_SIZE, STACK_TOP, paging::NO_EXECUTE)
		&& symbols::map_trampolines();
}

// The entry of running for the processor that calls it
Program *&running_here()
{
	const auto *self = cpu::current();
	return running[self != nullptr ? self->number : 0];
}

// The running program with that number (0: the one running here);
// running_lock held
Program *running_program(const std::uint32_t number)
{
	if (number == 0) {
		return running_here();
	}
	for (auto *program : running) {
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
	default:
		return limits.address_space;
	}
}

} // namespace qos::program::detail

using namespace qos::program::detail;

namespace qos::program {

QOS_CALL bool load(const Source &source, const std::string_view name, const std::span<const std::string_view> arguments,
	Program &program, Failure &failure)
{
	failure.import.length = 0;
	failure.read_failed = false;
	failure.arguments_too_big = arguments.size() > qos::arguments::MAX_COUNT
		|| arguments_size(name, arguments) > qos::arguments::MAX_BYTES;
	if (failure.arguments_too_big || source.size() < sizeof(elf::Header)) {
		return false;
	}
	elf::Header header;
	if (!source.read(0, std::span<char>{reinterpret_cast<char *>(&header), sizeof(header)})) {
		failure.read_failed = true;
		return false;
	}
	if (!valid_header(header, source.size()) || header.phnum > MAX_PROGRAM_HEADERS) {
		return false;
	}
	elf::ProgramHeader headers[MAX_PROGRAM_HEADERS];
	if (!source.read(header.phoff, std::span<char>{reinterpret_cast<char *>(headers), header.phnum * sizeof(elf::ProgramHeader)})) {
		failure.read_failed = true;
		return false;
	}

	const auto space = paging::create_space();
	if (space == 0) {
		return false;
	}
	const auto previous = paging::active_space();
	paging::activate(space);
	std::uintptr_t stack_top = STACK_TOP;
	const bool loaded = load_into(source, headers, header, failure);
	if (loaded) {
		write_arguments(name, arguments, stack_top);
	}
	paging::activate(previous);
	if (!loaded) {
		paging::destroy_space(space);
		return false;
	}

	program = Program{space, header.entry, stack_top, HEAP_START, ++last_number};
	return true;
}

QOS_CALL const Program *current()
{
	return running_here();
}

QOS_CALL std::uint32_t run(Program &program)
{
	{
		const SpinLock::Hold hold{running_lock};
		running_here() = &program;
	}
	const auto code = usermode::run(program.space, program.entry, program.stack_top);
	const SpinLock::Hold hold{running_lock};
	running_here() = nullptr;
	return code;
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

// Runs in a system call on the program's AP, so its space is the active
// one there and nothing else changes it meanwhile (qos/kernel/paging.h);
// frames has its own lock.
QOS_CALL std::uintptr_t grow_heap(const std::uint32_t pages)
{
	auto *program = running_here();
	if (program == nullptr || pages > HEAP_GROW_MAX) {
		return 0;
	}
	const auto start = program->heap_end;
	const std::uint64_t end = std::uint64_t{start} + std::uint64_t{pages} * paging::PAGE_SIZE;
	std::uint64_t data_limit;
	{
		const SpinLock::Hold hold{running_lock};	// another processor may set it
		data_limit = program->limits.data.current;
	}
	if (end > HEAP_END || end - HEAP_START > data_limit) {
		return 0;
	}
	for (std::uintptr_t page = start; page < end; page += paging::PAGE_SIZE) {
		const auto frame = frames::allocate();
		if (frame == 0 || !paging::map(page, frame, paging::USER | paging::WRITABLE | paging::NO_EXECUTE)) {
			if (frame != 0) {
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

QOS_CALL void end(const Program &program, const std::uint32_t exit_code)
{
	events::release(program.number);	// its topics, subscriptions and mailbox
	programs::announce_end(program.number, exit_code);
}

QOS_CALL void free_memory(const Program &program)
{
	paging::destroy_space(program.space);
}

QOS_CALL void unload(const Program &program)
{
	end(program, ::programs::FAILED);
	free_memory(program);
}

} // namespace qos::program
