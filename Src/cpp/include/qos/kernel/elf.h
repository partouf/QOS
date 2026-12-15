#pragma once

// The parts of the 32-bit ELF format the program loader needs
// (System V ABI, i386 supplement).

#include "qos/memory.h"

#include <cstdint>

namespace qos::elf {

constexpr std::uint8_t MAGIC[4] = {0x7F, 'E', 'L', 'F'};
constexpr std::uint8_t CLASS_32 = 1;	// e_ident[4]
constexpr std::uint8_t DATA_LSB = 1;	// e_ident[5]: little-endian
constexpr std::uint16_t TYPE_EXEC = 2;
constexpr std::uint16_t TYPE_DYN = 3;	// position-independent (PIE, shared object)
constexpr std::uint16_t MACHINE_386 = 3;

constexpr std::uint32_t PT_LOAD = 1;
constexpr std::uint32_t PT_DYNAMIC = 2;
constexpr std::uint32_t PT_INTERP = 3;	// the path of the dynamic loader
constexpr std::uint32_t PT_NOTE = 4;
constexpr std::uint32_t PT_TLS = 7;	// thread-local storage (QOS has none)
constexpr std::uint32_t PT_GNU_RELRO = 0x6474E552;	// read-only after relocation
constexpr std::uint32_t PF_X = 1;
constexpr std::uint32_t PF_W = 2;
constexpr std::uint32_t PF_R = 4;

struct Header {
	std::uint8_t ident[16];
	std::uint16_t type;
	std::uint16_t machine;
	std::uint32_t version;
	std::uint32_t entry;
	std::uint32_t phoff;		// program headers: file offset
	std::uint32_t shoff;
	std::uint32_t flags;
	std::uint16_t ehsize;
	std::uint16_t phentsize;	// size of one program header
	std::uint16_t phnum;		// number of program headers
	std::uint16_t shentsize;
	std::uint16_t shnum;
	std::uint16_t shstrndx;
};
static_assert(sizeof(Header) == 52);

struct ProgramHeader {
	std::uint32_t type;
	std::uint32_t offset;		// in the file
	std::uint32_t vaddr;		// where it goes
	std::uint32_t paddr;
	std::uint32_t filesz;		// bytes in the file
	std::uint32_t memsz;		// bytes in memory (more: zero-filled, .bss)
	std::uint32_t flags;		// PF_*
	std::uint32_t align;
};
static_assert(sizeof(ProgramHeader) == 32);

// Entries of the PT_DYNAMIC table
struct Dynamic {
	std::int32_t tag;
	std::uint32_t value;
};
constexpr std::int32_t DT_NULL = 0;
constexpr std::int32_t DT_NEEDED = 1;		// needs another library
constexpr std::int32_t DT_PLTRELSZ = 2;	// size of the DT_JMPREL table
constexpr std::int32_t DT_HASH = 4;		// the symbols' hash table (sysv)
constexpr std::int32_t DT_STRTAB = 5;		// names of the dynamic symbols
constexpr std::int32_t DT_SYMTAB = 6;		// dynamic symbols
constexpr std::int32_t DT_RELA = 7;		// relocations with addend (not on i386)
constexpr std::int32_t DT_STRSZ = 10;
constexpr std::int32_t DT_SYMENT = 11;
constexpr std::int32_t DT_INIT = 12;
constexpr std::int32_t DT_FINI = 13;
constexpr std::int32_t DT_SONAME = 14;
constexpr std::int32_t DT_REL = 17;		// relocations (no addend)
constexpr std::int32_t DT_RELSZ = 18;
constexpr std::int32_t DT_RELENT = 19;
constexpr std::int32_t DT_PLTREL = 20;		// DT_REL or DT_RELA: type of DT_JMPREL
constexpr std::int32_t DT_TEXTREL = 22;	// relocations in read-only segments
constexpr std::int32_t DT_JMPREL = 23;		// PLT relocations
constexpr std::int32_t DT_INIT_ARRAY = 25;
constexpr std::int32_t DT_FINI_ARRAY = 26;
constexpr std::int32_t DT_INIT_ARRAYSZ = 27;
constexpr std::int32_t DT_FINI_ARRAYSZ = 28;
constexpr std::int32_t DT_PREINIT_ARRAY = 32;

// Entries of DT_SYMTAB
struct Symbol {
	std::uint32_t name;		// offset in DT_STRTAB
	std::uint32_t value;
	std::uint32_t size;
	std::uint8_t info;
	std::uint8_t other;
	std::uint16_t section;		// SHN_UNDEF: defined elsewhere (an import)
};
static_assert(sizeof(Symbol) == 16);
constexpr std::uint16_t SHN_UNDEF = 0;
constexpr std::uint8_t STB_WEAK = 2;	// binding: info >> 4
constexpr std::uint8_t STT_FUNC = 2;	// type: info & 0xF

struct Relocation {
	std::uint32_t offset;
	std::uint32_t info;		// symbol << 8 | type
};
constexpr std::uint32_t R_386_NONE = 0;
constexpr std::uint32_t R_386_32 = 1;		// word += address of the symbol
constexpr std::uint32_t R_386_COPY = 5;	// copy the symbol's bytes (a library's variable) here
constexpr std::uint32_t R_386_GLOB_DAT = 6;	// word = address of the symbol
constexpr std::uint32_t R_386_JUMP_SLOT = 7;	// GOT slot of a PLT entry = address of the symbol
constexpr std::uint32_t R_386_RELATIVE = 8;	// word += load base
constexpr std::uint32_t R_386_IRELATIVE = 42;	// word = a resolver's result (GNU ifunc: refused, it would run code)

// An ELF file of another class, byte order or machine than 32-bit x86
inline bool is_for_other_processor(const Header &header)
{
	return memcmp(header.ident, MAGIC, sizeof(MAGIC)) == 0
		&& (header.ident[4] != CLASS_32 || header.ident[5] != DATA_LSB || header.machine != MACHINE_386);
}

// The checks every loader needs: magic, 32-bit little-endian i386 of the
// given type, program headers of the right size inside the file
inline bool check_header(const Header &header, const std::uint32_t size, const std::uint16_t type)
{
	return size >= sizeof(Header)
		&& memcmp(header.ident, MAGIC, sizeof(MAGIC)) == 0
		&& header.ident[4] == CLASS_32 && header.ident[5] == DATA_LSB
		&& header.type == type && header.machine == MACHINE_386
		&& header.phentsize == sizeof(ProgramHeader)
		&& std::uint64_t{header.phoff} + std::uint64_t{header.phnum} * sizeof(ProgramHeader) <= size;
}

} // namespace qos::elf
