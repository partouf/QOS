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

#include "qos/qos.h"
#include "qos/paging.h"

#include <cstdint>

namespace qos::program {

constexpr std::uintptr_t STACK_TOP = 0xDFFF0000;	// in the user range, below the kernel area
constexpr std::uint32_t STACK_PAGES = 4;

struct Program {
	paging::Space space;
	std::uintptr_t entry;
	std::uintptr_t stack_top;
};

// False if the image isn't a valid program or memory runs out; then
// nothing is left allocated
QOS_CALL bool load(const void *image, std::uint32_t size, Program &program);

// Run it in ring 3 until it exits; returns its exit code
QOS_CALL std::uint32_t run(const Program &program);

// Free its address space
QOS_CALL void unload(const Program &program);

} // namespace qos::program
