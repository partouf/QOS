#pragma once

// Loading and running user programs (QKernel).
//
//   qos::program::Program program;
//   if (qos::program::load(image, size, program)) {
//       const auto code = qos::program::run(program);
//       qos::program::unload(program);
//   }
//
// load() takes a 32-bit i386 ELF executable from memory, creates an
// address space for it, maps every PT_LOAD segment at its address (pages
// zeroed, file bytes copied, the rest stays zero: .bss), makes segments
// without PF_W read-only, and maps a stack below STACK_TOP. Every value
// from the file is checked: segments must lie in the user range and in
// the file. Segments must not share pages (user.ld aligns them).
//
// Imports: a program linked against a module's import library has a
// PT_DYNAMIC. Before the read-only segments become read-only, every
// R_386_JUMP_SLOT / R_386_GLOB_DAT of an undefined symbol is looked up by
// its mangled name (symbols::lookup) and its slot set to the symbol's
// trampoline; the GOT is in the read-only segment (user.ld), so the
// program can't change it afterwards. An unknown symbol, another
// relocation type, DT_TEXTREL, DT_RELA or DT_INIT (.init code) refuse the
// program; DT_INIT_ARRAY / DT_PREINIT_ARRAY are run by the program's own
// _start (Src/user/runtime/crt0.cpp).
//
// Every program also gets the trampoline page at symbols::TRAMPOLINES
// (read-only, shared); a segment that covers it is refused.

#include "qos/qos.h"
#include "qos/paging.h"
#include "qos/symbols.h"

#include <cstdint>
#include <string_view>

namespace qos::program {

constexpr std::uintptr_t STACK_TOP = 0xDFFF0000;	// in the user range, below the kernel area
constexpr std::uint32_t STACK_PAGES = 4;

struct Program {
	paging::Space space;
	std::uintptr_t entry;
	std::uintptr_t stack_top;
};

// Why load() failed, as far as it says more than "not valid"
struct Failure {
	// The first import that no module exports (its mangled name, cut off
	// at MAX_MANGLED_NAME); empty if that wasn't the problem
	char import[symbols::MAX_MANGLED_NAME];
	std::uint32_t import_length;

	constexpr std::string_view unresolved_import() const { return {import, import_length}; }
};

// False if the image isn't a valid program, an import can't be resolved
// (failure names it) or memory runs out; then nothing is left allocated
QOS_CALL bool load(const void *image, std::uint32_t size, Program &program, Failure &failure);

// Run it in ring 3 until it exits; returns its exit code
QOS_CALL std::uint32_t run(const Program &program);

// Free its address space
QOS_CALL void unload(const Program &program);

} // namespace qos::program
