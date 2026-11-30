#pragma once

// The parts of the 32-bit ELF format the program loader needs
// (System V ABI, i386 supplement).

#include <cstdint>

namespace qos::elf {

constexpr std::uint8_t MAGIC[4] = {0x7F, 'E', 'L', 'F'};
constexpr std::uint8_t CLASS_32 = 1;	// e_ident[4]
constexpr std::uint8_t DATA_LSB = 1;	// e_ident[5]: little-endian
constexpr std::uint16_t TYPE_EXEC = 2;
constexpr std::uint16_t MACHINE_386 = 3;

constexpr std::uint32_t PT_LOAD = 1;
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

} // namespace qos::elf
