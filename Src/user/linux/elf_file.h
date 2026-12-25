// A Linux program's file, loaded at the start, and again by exec, over the
// program before: a static one at the addresses it asks for; a
// position-independent one (PIE) where there is room, with its interpreter
// (PT_INTERP: Linux's dynamic loader, which then loads the shared libraries
// itself through mmap) next to it
#pragma once

#include "signatures.h"

#include <cstdint>
#include <cstdio>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace linux_layer::elf_file {

// What the program's start needs to know (initial_stack.h)
struct Image {
	std::uintptr_t entry;	// where it starts: the interpreter's entry if it has one
	std::uintptr_t program_entry;	// the program's own (AT_ENTRY)
	std::uintptr_t program_headers;	// where they are in memory, 0 if no segment holds them
	std::uint32_t program_header_count;
	std::uintptr_t interpreter_base;	// where the interpreter is (AT_BASE), 0: none
};

// A program of this one's width: ELF64 for x86_64 in the 64-bit image,
// ELF32 for i386 in the 32-bit one
#if defined(__x86_64__)
struct ProgramHeader {
	std::uint32_t type;
	std::uint32_t flags;
	std::uint64_t offset;
	std::uint64_t address;
	std::uint64_t physical;
	std::uint64_t file_size;
	std::uint64_t memory_size;
	std::uint64_t alignment;
};
static_assert(sizeof(ProgramHeader) == 56);
#else
struct ProgramHeader {
	std::uint32_t type;
	std::uint32_t offset;
	std::uint32_t address;
	std::uint32_t physical;
	std::uint32_t file_size;
	std::uint32_t memory_size;
	std::uint32_t flags;
	std::uint32_t alignment;
};
static_assert(sizeof(ProgramHeader) == 32);
#endif

struct Close {
	void operator()(std::FILE *file) const { std::fclose(file); }
};

// A program's file, open and checked: nothing of it is in memory yet
struct Program {
	std::unique_ptr<std::FILE, Close> file;
	std::uintptr_t entry;
	std::uintptr_t headers_offset;
	std::vector<ProgramHeader> headers;
	bool is_qos;	// it has QOS's note (qos/abi/program_note.h): not one to load here
	bool is_position_independent;	// ET_DYN: where there is room
	std::optional<signatures::SignedFile> signature;	// if it is signed: read through it
	std::string interpreter;	// PT_INTERP's path, empty: none (a static program)
};

// Open and check the file at path; else why it can't be run
std::expected<Program, std::string_view> open(const char *path);

// Whether it is signed to have memory writable and executable at once
bool may_write_code(const Program &program);

// Its segments into pages below the heap (memory.h), each with the
// protection it asks for, after clearing those of the program before, and
// its interpreter's; else what went wrong, and then neither is there
std::expected<Image, std::string_view> place(Program &program);

} // namespace linux_layer::elf_file
