#pragma once

// The parts of the 32-bit ELF format the program loader needs
// (System V ABI, i386 supplement). In 64-bit code (QKernel in the 64-bit
// image, Docs/LongMode.md) the 64-bit format under the same names (System V
// ABI, AMD64 supplement): that image's modules and programs are all 64-bit.

#include "qos/qos.h"

#include <cstdint>

namespace qos::elf {

constexpr std::uint8_t MAGIC[4] = {0x7F, 'E', 'L', 'F'};
constexpr std::uint8_t CLASS_32 = 1;	// e_ident[4]
constexpr std::uint8_t CLASS_64 = 2;
constexpr std::uint8_t DATA_LSB = 1;	// e_ident[5]: little-endian
constexpr std::uint16_t TYPE_EXEC = 2;
constexpr std::uint16_t TYPE_DYN = 3;	// position-independent (PIE, shared object)
constexpr std::uint16_t MACHINE_386 = 3;
constexpr std::uint16_t MACHINE_X86_64 = 62;
#if defined(__x86_64__)
constexpr std::uint8_t CLASS = CLASS_64;	// what this kernel loads
constexpr std::uint16_t MACHINE = MACHINE_X86_64;
using Address = std::uint64_t;			// an address, offset or size field
#else
constexpr std::uint8_t CLASS = CLASS_32;
constexpr std::uint16_t MACHINE = MACHINE_386;
using Address = std::uint32_t;
#endif

constexpr std::uint32_t PT_LOAD = 1;
constexpr std::uint32_t PT_DYNAMIC = 2;
constexpr std::uint32_t PT_INTERP = 3;	// the path of the dynamic loader
constexpr std::uint32_t PT_NOTE = 4;
constexpr std::uint32_t PT_TLS = 7;	// thread-local storage (QOS has none)
constexpr std::uint32_t PT_GNU_RELRO = 0x6474E552;	// read-only after relocation
constexpr std::uint32_t PF_X = 1;
constexpr std::uint32_t PF_W = 2;
constexpr std::uint32_t PF_R = 4;

#if defined(__x86_64__)
struct Header {
	std::uint8_t ident[16];
	std::uint16_t type;
	std::uint16_t machine;
	std::uint32_t version;
	std::uint64_t entry;
	std::uint64_t phoff;		// program headers: file offset
	std::uint64_t shoff;
	std::uint32_t flags;
	std::uint16_t ehsize;
	std::uint16_t phentsize;	// size of one program header
	std::uint16_t phnum;		// number of program headers
	std::uint16_t shentsize;
	std::uint16_t shnum;
	std::uint16_t shstrndx;
};
static_assert(sizeof(Header) == 64);

struct ProgramHeader {
	std::uint32_t type;
	std::uint32_t flags;		// PF_*
	std::uint64_t offset;		// in the file
	std::uint64_t vaddr;		// where it goes
	std::uint64_t paddr;
	std::uint64_t filesz;		// bytes in the file
	std::uint64_t memsz;		// bytes in memory (more: zero-filled, .bss)
	std::uint64_t align;
};
static_assert(sizeof(ProgramHeader) == 56);

// Entries of the PT_DYNAMIC table
struct Dynamic {
	std::int64_t tag;
	std::uint64_t value;
};
#else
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
#endif
constexpr std::int32_t DT_NULL = 0;
constexpr std::int32_t DT_NEEDED = 1;		// needs another library
constexpr std::int32_t DT_PLTRELSZ = 2;	// size of the DT_JMPREL table
constexpr std::int32_t DT_HASH = 4;		// the symbols' hash table (sysv)
constexpr std::int32_t DT_STRTAB = 5;		// names of the dynamic symbols
constexpr std::int32_t DT_SYMTAB = 6;		// dynamic symbols
constexpr std::int32_t DT_RELA = 7;		// relocations with addend (not on i386; all on x86-64)
constexpr std::int32_t DT_RELASZ = 8;
constexpr std::int32_t DT_RELAENT = 9;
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
#if defined(__x86_64__)
struct Symbol {
	std::uint32_t name;		// offset in DT_STRTAB
	std::uint8_t info;
	std::uint8_t other;
	std::uint16_t section;		// SHN_UNDEF: defined elsewhere (an import)
	std::uint64_t value;
	std::uint64_t size;
};
static_assert(sizeof(Symbol) == 24);
#else
struct Symbol {
	std::uint32_t name;		// offset in DT_STRTAB
	std::uint32_t value;
	std::uint32_t size;
	std::uint8_t info;
	std::uint8_t other;
	std::uint16_t section;		// SHN_UNDEF: defined elsewhere (an import)
};
static_assert(sizeof(Symbol) == 16);
#endif
constexpr std::uint16_t SHN_UNDEF = 0;
constexpr std::uint8_t STB_WEAK = 2;	// binding: info >> 4
constexpr std::uint8_t STT_FUNC = 2;	// type: info & 0xF

#if defined(__x86_64__)
// x86-64 has only relocations with an addend (DT_RELA)
struct Relocation {
	std::uint64_t offset;
	std::uint64_t info;		// symbol << 32 | type
	std::int64_t addend;
};
static_assert(sizeof(Relocation) == 24);
constexpr std::int32_t DT_RELOCATIONS = DT_RELA;	// the kind this kernel loads, its size and entry size
constexpr std::int32_t DT_RELOCATIONS_SIZE = DT_RELASZ;
constexpr std::int32_t DT_RELOCATIONS_ENTRY = DT_RELAENT;
constexpr std::int32_t DT_OTHER_RELOCATIONS = DT_REL;	// refused
constexpr std::uint32_t relocation_type(const Relocation &r) { return static_cast<std::uint32_t>(r.info); }
constexpr std::uint32_t relocation_symbol(const Relocation &r) { return static_cast<std::uint32_t>(r.info >> 32); }
#else
struct Relocation {
	std::uint32_t offset;
	std::uint32_t info;		// symbol << 8 | type
};
constexpr std::int32_t DT_RELOCATIONS = DT_REL;
constexpr std::int32_t DT_RELOCATIONS_SIZE = DT_RELSZ;
constexpr std::int32_t DT_RELOCATIONS_ENTRY = DT_RELENT;
constexpr std::int32_t DT_OTHER_RELOCATIONS = DT_RELA;
constexpr std::uint32_t relocation_type(const Relocation &r) { return r.info & 0xFF; }
constexpr std::uint32_t relocation_symbol(const Relocation &r) { return r.info >> 8; }
#endif
constexpr std::uint32_t R_386_NONE = 0;
constexpr std::uint32_t R_386_32 = 1;		// word += address of the symbol
constexpr std::uint32_t R_386_COPY = 5;	// copy the symbol's bytes (a library's variable) here
constexpr std::uint32_t R_386_GLOB_DAT = 6;	// word = address of the symbol
constexpr std::uint32_t R_386_JUMP_SLOT = 7;	// GOT slot of a PLT entry = address of the symbol
constexpr std::uint32_t R_386_RELATIVE = 8;	// word += load base
constexpr std::uint32_t R_386_IRELATIVE = 42;	// word = a resolver's result (GNU ifunc: refused, it would run code)
// x86-64's (the same numbers as i386's for these four, but on 8-byte words,
// with the addend in the relocation)
constexpr std::uint32_t R_X86_64_NONE = 0;
constexpr std::uint32_t R_X86_64_64 = 1;		// word = address of the symbol + addend
constexpr std::uint32_t R_X86_64_COPY = 5;		// copy the symbol's bytes (a library's variable) here
constexpr std::uint32_t R_X86_64_GLOB_DAT = 6;	// word = address of the symbol
constexpr std::uint32_t R_X86_64_JUMP_SLOT = 7;	// GOT slot of a PLT entry = address of the symbol
constexpr std::uint32_t R_X86_64_RELATIVE = 8;	// word = load base + addend

// An ELF file of another class, byte order or machine than this kernel's
// (32-bit x86, or x86-64 in the 64-bit image)
QOS_CALL bool is_for_other_processor(const Header &header);

// The checks every loader needs: magic, little-endian, CLASS and MACHINE,
// of the given type, program headers of the right size inside the file
QOS_CALL bool check_header(const Header &header, std::uint32_t size, std::uint16_t type);

} // namespace qos::elf
