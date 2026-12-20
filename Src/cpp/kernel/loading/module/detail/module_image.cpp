// A module's image in the module area (see module_image.h)
#include "module_image.h"

#include "qos/kernel/frames.h"
#include "qos/kernel/paging.h"
#include "qos/memory.h"
#include "qos/string.h"

#include <cstdint>
#include <string_view>

namespace qos::module::detail {

std::uint64_t page_down(const std::uint64_t address) { return address & ~std::uint64_t{paging::PAGE_SIZE - 1}; }
std::uint64_t page_up(const std::uint64_t address) { return page_down(address + paging::PAGE_SIZE - 1); }

std::uint64_t reserved_size(const elf::ProgramHeader *headers, const std::uint32_t count, const std::uint32_t size)
{
	std::uint64_t end = 0;
	for (std::uint32_t i = 0; i < count; ++i) {
		const auto &a = headers[i];
		if (a.type != elf::PT_LOAD || a.memsz == 0) {
			continue;
		}
		if (a.filesz > a.memsz || std::uint64_t{a.offset} + a.filesz > size) {
			return 0;
		}
		for (std::uint32_t j = 0; j < i; ++j) {
			const auto &b = headers[j];
			if (b.type == elf::PT_LOAD && b.memsz != 0
				&& page_down(a.vaddr) < page_up(std::uint64_t{b.vaddr} + b.memsz)
				&& page_down(b.vaddr) < page_up(std::uint64_t{a.vaddr} + a.memsz)) {
				return 0;	// pages shared: permissions would clash
			}
		}
		if (std::uint64_t{a.vaddr} + a.memsz > end) {
			end = std::uint64_t{a.vaddr} + a.memsz;
		}
	}
	return page_up(end);
}

// Map zeroed, writable kernel pages over [start, end); flags adds
// paging::NO_EXECUTE or not
bool map_zeroed(const std::uintptr_t start, const std::uintptr_t end, const std::uint32_t flags)
{
	for (std::uintptr_t page = start; page < end; page += paging::PAGE_SIZE) {
		const auto frame = frames::allocate_low();
		if (frame == frames::Frame::NONE || !paging::map(page, frame, paging::WRITABLE | flags)) {
			if (frame != frames::Frame::NONE) {
				frames::free(frame);
			}
			return false;
		}
		memset(reinterpret_cast<void *>(page), 0, paging::PAGE_SIZE);
	}
	return true;
}

void unmap_and_free(const std::uintptr_t start, const std::uintptr_t end)
{
	for (std::uintptr_t page = start; page < end; page += paging::PAGE_SIZE) {
		if (const auto frame = paging::frame_at(page); frame != frames::Frame::NONE) {
			paging::unmap(page);
			frames::free(frame);
		}
	}
}

void make_read_only(const std::uintptr_t start, const std::uintptr_t end)
{
	for (std::uintptr_t page = page_down(start); page < end; page += paging::PAGE_SIZE) {
		paging::make_read_only(page);
	}
}

// Apply one relocation table. R_386_RELATIVE: word += base (x86-64's
// R_X86_64_RELATIVE: word = base + addend). R_386_JUMP_SLOT / R_386_GLOB_DAT
// (the same on x86-64) of an undefined symbol (an import from another
// module): word = the address of that module's exported function, a direct
// call in ring 0. Anything else refuses the module.
bool apply_relocations(const std::uintptr_t base, const std::uint32_t size, const elf::Address table, const elf::Address table_size,
	const elf::Address symtab, const elf::Address strtab, const elf::Address strsz, symbols::Unresolved &unresolved)
{
	if (table_size == 0) {
		return true;
	}
	if (table_size % sizeof(elf::Relocation) != 0 || std::uint64_t{table} + table_size > size) {
		return false;
	}
	const auto *relocations = reinterpret_cast<const elf::Relocation *>(base + table);
	for (std::uint32_t i = 0; i < table_size / sizeof(elf::Relocation); ++i) {
		const auto &r = relocations[i];
#if defined(__x86_64__)
		if (r.offset % sizeof(std::uintptr_t) != 0 || r.offset > size || r.offset + sizeof(std::uintptr_t) > size) {
			return false;
		}
#else
		if (r.offset % 4 != 0 || std::uint64_t{r.offset} + 4 > size) {
			return false;
		}
#endif
		auto &word = *reinterpret_cast<std::uintptr_t *>(base + r.offset);
#if defined(__x86_64__)
		const auto type = elf::relocation_type(r);
		const auto symbol_index = elf::relocation_symbol(r);
		if (type == elf::R_X86_64_RELATIVE && symbol_index == 0) {
			word = base + static_cast<std::uintptr_t>(r.addend);
			continue;
		}
		if (type != elf::R_X86_64_JUMP_SLOT && type != elf::R_X86_64_GLOB_DAT) {
			return false;
		}
		const std::uint64_t entry = std::uint64_t{symtab} + std::uint64_t{symbol_index} * sizeof(elf::Symbol);
		if (symbol_index == 0 || entry + sizeof(elf::Symbol) > size) {
			return false;
		}
#else
		const std::uint32_t type = elf::relocation_type(r);
		if (type == elf::R_386_RELATIVE && elf::relocation_symbol(r) == 0) {
			word += base;
			continue;
		}
		if (type != elf::R_386_JUMP_SLOT && type != elf::R_386_GLOB_DAT) {
			return false;
		}
		const std::uint64_t entry = std::uint64_t{symtab} + std::uint64_t{elf::relocation_symbol(r)} * sizeof(elf::Symbol);
		if (elf::relocation_symbol(r) == 0 || entry + sizeof(elf::Symbol) > size) {
			return false;
		}
#endif
		const auto &symbol = *reinterpret_cast<const elf::Symbol *>(base + static_cast<std::uintptr_t>(entry));
		if (symbol.section != elf::SHN_UNDEF || symbol.name >= strsz || std::uint64_t{strtab} + strsz > size) {
			return false;
		}
		const auto *name = reinterpret_cast<const char *>(base + strtab + symbol.name);
		const auto room = strsz - symbol.name;
		const auto length = qos::strnlen(name, room);
		const auto id = length < room ? symbols::lookup(std::string_view{name, length}) : symbols::NONE;
		if (id == symbols::NONE) {
			unresolved.length = length < sizeof(unresolved.name) ? length : sizeof(unresolved.name);
			memcpy(unresolved.name, name, unresolved.length);
			return false;
		}
		word = reinterpret_cast<std::uintptr_t>(symbols::function(id));
	}
	return true;
}

// Apply the module's relocations; false if it isn't acceptable. Imports
// (DT_NEEDED, DT_JMPREL) are bound to registered exports; the constructor
// and destructor arrays are noted in arrays; DT_INIT, DT_FINI, preinit and
// text relocations are refused.
bool relocate(const std::uintptr_t base, const std::uint32_t size, const elf::ProgramHeader &dynamic,
	symbols::Unresolved &unresolved, Arrays &arrays)
{
	if (std::uint64_t{dynamic.vaddr} + dynamic.memsz > size) {
		return false;
	}
	const auto *entry = reinterpret_cast<const elf::Dynamic *>(base + dynamic.vaddr);
	const auto count = dynamic.memsz / sizeof(elf::Dynamic);
	elf::Address rel = 0, rel_size = 0, rel_entry = sizeof(elf::Relocation);
	elf::Address jmprel = 0, jmprel_size = 0, plt_type = elf::DT_RELOCATIONS;
	elf::Address symtab = 0, syment = sizeof(elf::Symbol), strtab = 0, strsz = 0;
	for (std::uint32_t i = 0; i < count && entry[i].tag != elf::DT_NULL; ++i) {
		const auto value = entry[i].value;
		switch (entry[i].tag) {
		case elf::DT_RELOCATIONS: rel = value; break;
		case elf::DT_RELOCATIONS_SIZE: rel_size = value; break;
		case elf::DT_RELOCATIONS_ENTRY: rel_entry = value; break;
		case elf::DT_JMPREL: jmprel = value; break;
		case elf::DT_PLTRELSZ: jmprel_size = value; break;
		case elf::DT_PLTREL: plt_type = value; break;
		case elf::DT_SYMTAB: symtab = value; break;
		case elf::DT_SYMENT: syment = value; break;
		case elf::DT_STRTAB: strtab = value; break;
		case elf::DT_STRSZ: strsz = value; break;
		case elf::DT_INIT_ARRAY: arrays.constructors = value; break;
		case elf::DT_INIT_ARRAYSZ: arrays.constructors_size = value; break;
		case elf::DT_FINI_ARRAY: arrays.destructors = value; break;
		case elf::DT_FINI_ARRAYSZ: arrays.destructors_size = value; break;
		case elf::DT_INIT:
		case elf::DT_FINI:
		case elf::DT_PREINIT_ARRAY:
		case elf::DT_TEXTREL:
		case elf::DT_OTHER_RELOCATIONS:
			return false;
		default:
			break;	// DT_NEEDED (the mangled names say which module), DT_HASH, ...
		}
	}
	if (rel_entry != sizeof(elf::Relocation) || syment != sizeof(elf::Symbol) || plt_type != elf::DT_RELOCATIONS) {
		return false;
	}
	return apply_relocations(base, size, rel, rel_size, symtab, strtab, strsz, unresolved)
		&& apply_relocations(base, size, jmprel, jmprel_size, symtab, strtab, strsz, unresolved);
}

bool load_at(const std::uint8_t *image, const std::uint32_t size, const elf::Header &header,
	const std::uintptr_t base, const std::uint32_t reserved, symbols::Unresolved &unresolved, Arrays &arrays)
{
	const auto *headers = reinterpret_cast<const elf::ProgramHeader *>(image + header.phoff);
	const elf::ProgramHeader *dynamic = nullptr;

	for (std::uint32_t i = 0; i < header.phnum; ++i) {
		const auto &segment = headers[i];
		if (segment.type == elf::PT_DYNAMIC) {
			dynamic = &segment;
		}
		if (segment.type != elf::PT_LOAD || segment.memsz == 0) {
			continue;
		}
		const auto start = base + page_down(segment.vaddr);
		const auto end = base + page_up(std::uint64_t{segment.vaddr} + segment.memsz);
		if (!map_zeroed(start, end, (segment.flags & elf::PF_X) != 0 ? 0 : paging::NO_EXECUTE)) {
			return false;
		}
		memcpy(reinterpret_cast<void *>(base + segment.vaddr), image + segment.offset, segment.filesz);
	}

	if (dynamic != nullptr && !relocate(base, reserved, *dynamic, unresolved, arrays)) {
		return false;
	}
	// the arrays inside the module, whole words
	const auto fits = [reserved](const elf::Address start, const elf::Address bytes) {
		return bytes % sizeof(std::uintptr_t) == 0 && std::uint64_t{start} + bytes <= reserved;
	};
	if (!fits(arrays.constructors, arrays.constructors_size) || !fits(arrays.destructors, arrays.destructors_size)) {
		return false;
	}

	// only now drop write access: copying and relocating needed it
	for (std::uint32_t i = 0; i < header.phnum; ++i) {
		const auto &segment = headers[i];
		if ((segment.type == elf::PT_LOAD && (segment.flags & elf::PF_W) == 0)
			|| segment.type == elf::PT_GNU_RELRO) {
			make_read_only(base + segment.vaddr, base + segment.vaddr + segment.memsz);
		}
	}
	return true;
}

} // namespace qos::module::detail
