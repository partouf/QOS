#pragma once

// Ring 0 modules (QKernel): self-contained position-independent ELF files
// (PIE, type DYN) that run in kernel space.
//
//   qos::module::Module module;
//   if (qos::module::load(image, size, module)) {
//       const auto result = qos::module::run(module);	// calls module_main()
//       qos::module::unload(module);
//   }
//
// load() places the module at the next free address of the module area
// (shared by every address space), maps its segments as kernel pages,
// applies its relocations and makes code, read-only data and the RELRO
// range read-only. "Self-contained" is enforced: the module may not need
// other libraries, constructors or symbols from anywhere; the only
// relocations allowed are R_386_RELATIVE (word += base). Segments must not
// share pages. The entry, extern "C" std::uint32_t module_main(), runs in
// ring 0 on the caller's stack. The address range isn't reused after
// unload() yet (only the frames are).

#include "qos/qos.h"

#include <cstdint>

namespace qos::module {

struct Module {
	std::uintptr_t base;	// where it was placed
	std::uint32_t size;	// bytes reserved from base (whole pages)
	std::uintptr_t entry;
};

QOS_CALL bool load(const void *image, std::uint32_t size, Module &module);
QOS_CALL std::uint32_t run(const Module &module);
QOS_CALL void unload(const Module &module);

} // namespace qos::module
