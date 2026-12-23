// A link's symbols and relocations (see link.h)
#include "link.h"

#include "qos/kernel/symbols.h"
#include "qos/memory.h"
#include "qos/string.h"

#include <cstdint>
#include <string_view>

namespace qos::linker::detail {

// The System V ABI's hash of a symbol name (DT_HASH)
std::uint32_t elf_hash(const std::string_view name)
{
	std::uint32_t hash = 0;
	for (const char c : name) {
		hash = (hash << 4) + static_cast<unsigned char>(c);
		const auto high = hash & 0xF0000000;
		if (high != 0) {
			hash ^= high >> 24;
		}
		hash &= ~high;
	}
	return hash;
}

// The name at offset in the object's string table; empty if it isn't one
std::string_view Link::name_at(const Object &object, const std::uint32_t offset) const
{
	if (object.strtab == 0 || offset >= object.strsz) {
		return {};
	}
	const auto *text = reinterpret_cast<const char *>(object.base + object.strtab + offset);
	const auto room = object.strsz - offset;
	const auto length = qos::strnlen(text, room);
	return length < room ? std::string_view{text, length} : std::string_view{};
}

const elf::Symbol &Link::symbol_at(const Object &object, const std::uint32_t index) const
{
	return reinterpret_cast<const elf::Symbol *>(object.base + object.symtab)[index];
}

// The object's definition of name, through its hash table; nullptr if it
// has none. With canonical, the program's PLT entry for a function it
// imports counts too (its address is the function's address everywhere).
const elf::Symbol *Link::find(const Object &object, const std::string_view name, const bool canonical) const
{
	if (object.hash == 0) {
		return nullptr;
	}
	const auto *table = reinterpret_cast<const std::uint32_t *>(object.base + object.hash);
	const auto buckets = table[0];
	const auto *chains = table + 2 + buckets;
	std::uint32_t index = table[2 + elf_hash(name) % buckets];
	for (std::uint32_t steps = 0; index != 0 && index < object.symbol_count && steps < object.symbol_count; ++steps) {
		const auto &symbol = symbol_at(object, index);
		if (name_at(object, symbol.name) == name) {
			if (symbol.section != elf::SHN_UNDEF) {
				return &symbol;
			}
			if (canonical && symbol.value != 0 && (symbol.info & 0xF) == elf::STT_FUNC) {
				return &symbol;
			}
			return nullptr;
		}
		index = chains[index];
	}
	return nullptr;
}

// Where name is for a reference from objects_[from]: the program, the
// libraries in load order, then the module exports for programs. With
// skip_program (R_386_COPY) not the program, nor the modules. False if
// nothing defines it.
bool Link::resolve(const std::uint32_t from, const std::string_view name, const bool skip_program,
	std::uintptr_t &address, std::uint32_t &defined_in) const
{
	for (std::uint32_t i = skip_program ? 1 : 0; i < objects_.size(); ++i) {
		const auto *symbol = find(objects_[i], name, i == 0 && from != 0);
		if (symbol != nullptr) {
			address = objects_[i].base + symbol->value;
			defined_in = i;
			return true;
		}
	}
	if (skip_program) {
		return false;
	}
	const auto id = symbols::lookup(name);
	if (id == symbols::NONE || symbols::is_modules_only(id)) {
		return false;
	}
	address = symbols::trampoline_address(id);
	defined_in = MODULE_EXPORT;
	return true;
}

// Apply one relocation table of objects_[index]
bool Link::relocate_table(const std::uint32_t index, const std::uintptr_t table, const std::uint32_t size)
{
	const auto &object = objects_[index];
	if (size == 0) {
		return true;
	}
	if (size % sizeof(elf::Relocation) != 0 || !inside(object, object.base + table, size)) {
		return false;
	}
	const auto *relocations = reinterpret_cast<const elf::Relocation *>(object.base + table);
#if defined(__x86_64__)
	// x86-64: the same kinds on 8-byte words, the addend in the relocation
	for (std::uint32_t i = 0; i < size / sizeof(elf::Relocation); ++i) {
		const auto &relocation = relocations[i];
		const auto type = elf::relocation_type(relocation);
		const auto symbol_index = elf::relocation_symbol(relocation);
		const std::uintptr_t where = object.base + relocation.offset;
		constexpr std::uint32_t WORD = sizeof(std::uintptr_t);
		if (type == elf::R_X86_64_NONE) {
			continue;
		}
		if (type == elf::R_X86_64_RELATIVE) {
			if (symbol_index != 0 || where % WORD != 0 || !may_write(index, where, WORD)) {
				return false;
			}
			*reinterpret_cast<std::uintptr_t *>(where) = object.base + static_cast<std::uintptr_t>(relocation.addend);
			continue;
		}
		if ((type != elf::R_X86_64_64 && type != elf::R_X86_64_GLOB_DAT && type != elf::R_X86_64_JUMP_SLOT
			    && type != elf::R_X86_64_COPY)
			|| symbol_index == 0 || symbol_index >= object.symbol_count) {
			return false;	// ifunc (R_X86_64_IRELATIVE), TLS, ...: refused
		}
		const auto &symbol = symbol_at(object, symbol_index);
		const auto name = name_at(object, symbol.name);
		if (name.empty()) {
			return false;
		}
		std::uintptr_t address = 0;
		std::uint32_t defined_in = 0;
		if (type == elf::R_X86_64_COPY) {
			// the program's copy of a library's variable, with its first value
			if (index != 0 || !resolve(index, name, true, address, defined_in) || !may_write(index, where, symbol.size)
				|| !inside(objects_[defined_in], address, symbol.size)) {
				name_failure(failure_.import, name);
				return false;
			}
			memcpy(reinterpret_cast<void *>(where), reinterpret_cast<const void *>(address), symbol.size);
			continue;
		}
		if (where % WORD != 0 || !may_write(index, where, WORD)) {
			return false;
		}
		if (!resolve(index, name, false, address, defined_in)) {
			if ((symbol.info >> 4) != elf::STB_WEAK) {
				name_failure(failure_.import, name);
				return false;
			}
			address = 0;	// an undefined weak symbol
		}
		*reinterpret_cast<std::uintptr_t *>(where) =
			type == elf::R_X86_64_64 ? address + static_cast<std::uintptr_t>(relocation.addend) : address;
	}
#else
	for (std::uint32_t i = 0; i < size / sizeof(elf::Relocation); ++i) {
		const auto &relocation = relocations[i];
		const std::uint32_t type = relocation.info & 0xFF;
		const std::uint32_t symbol_index = relocation.info >> 8;
		const std::uintptr_t where = object.base + relocation.offset;
		if (type == elf::R_386_NONE) {
			continue;
		}
		if (type == elf::R_386_RELATIVE) {
			if (symbol_index != 0 || where % 4 != 0 || !may_write(index, where, 4)) {
				return false;
			}
			*reinterpret_cast<std::uint32_t *>(where) += object.base;
			continue;
		}
		if ((type != elf::R_386_32 && type != elf::R_386_GLOB_DAT && type != elf::R_386_JUMP_SLOT
			    && type != elf::R_386_COPY)
			|| symbol_index == 0 || symbol_index >= object.symbol_count) {
			return false;	// ifunc (R_386_IRELATIVE), TLS, ...: refused
		}
		const auto &symbol = symbol_at(object, symbol_index);
		const auto name = name_at(object, symbol.name);
		if (name.empty()) {
			return false;
		}
		std::uintptr_t address = 0;
		std::uint32_t defined_in = 0;
		if (type == elf::R_386_COPY) {
			// the program's copy of a library's variable, with its first value
			if (index != 0 || !resolve(index, name, true, address, defined_in) || !may_write(index, where, symbol.size)
				|| !inside(objects_[defined_in], address, symbol.size)) {
				name_failure(failure_.import, name);
				return false;
			}
			memcpy(reinterpret_cast<void *>(where), reinterpret_cast<const void *>(address), symbol.size);
			continue;
		}
		if (where % 4 != 0 || !may_write(index, where, 4)) {
			return false;
		}
		if (!resolve(index, name, false, address, defined_in)) {
			if ((symbol.info >> 4) != elf::STB_WEAK) {
				name_failure(failure_.import, name);
				return false;
			}
			address = 0;	// an undefined weak symbol
		}
		auto &word = *reinterpret_cast<std::uint32_t *>(where);
		word = type == elf::R_386_32 ? word + address : address;
	}
#endif
	return true;
}

// Every object's relocations: the libraries first, so a variable the
// program copies (R_386_COPY) has its relocated value then
bool Link::relocate_all()
{
	for (std::uint32_t i = 1; i <= objects_.size(); ++i) {
		const auto index = i % objects_.size();	// 1, 2, ..., then 0
		const auto &object = objects_[index];
		if (!relocate_table(index, object.rel, object.rel_size)
			|| !relocate_table(index, object.jmprel, object.jmprel_size)) {
			return false;
		}
	}
	return true;
}

} // namespace qos::linker::detail
