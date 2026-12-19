#pragma once

// Ring 0 modules (QKernel): self-contained position-independent ELF files
// (PIE, type DYN) that run in kernel space.
//
//   qos::module::Module module;
//   if (qos::module::load(image, size, module)) {
//       const auto *info = qos::module::describe(module);	// calls qos_module()
//       if (info != nullptr) { ... info->exports[i].invoke(words) ... }
//       qos::module::unload(module);
//   }
//
// load() places the module at the next free address of the module area
// (shared by every address space), maps its segments as kernel pages,
// applies its relocations and makes code, read-only data and the RELRO
// range read-only. Its relocations are R_386_RELATIVE (word += base) and
// imports of other modules' exports (DT_NEEDED, R_386_JUMP_SLOT /
// R_386_GLOB_DAT), bound straight to the registered functions; anything
// else (constructors, other relocations, unknown symbols) refuses it.
// Segments must not share pages. The entry point, extern "C" qos_module() (written by
// QOS_MODULE, qos/abi/module_api.h), runs in ring 0 on the caller's stack and
// returns the module's ModuleInfo: name, flags and exports. describe()
// calls it and checks everything in it, because a module file can't be
// trusted: magic and version, names (always lowercase, module_api::
// valid_name), and that every pointer (names, export table, invokers)
// lies inside the module. The address range isn't reused after unload()
// yet (only the frames are).
//
// QKernel then registers the exports with qos::symbols (their mangled
// names), which user programs call through INT 0x81. Modules that export
// stay loaded.

#include "qos/qos.h"
#include "qos/abi/module_api.h"
#include "qos/kernel/symbols.h"

#include <cstdint>

namespace qos::module {

struct Module {
	std::uintptr_t base;	// where it was placed
	std::uint32_t size;	// bytes reserved from base (whole pages)
	std::uintptr_t entry;
	// its static objects' constructors and destructors (DT_INIT_ARRAY,
	// DT_FINI_ARRAY: the module runtime's __cxa_atexit records the
	// destructors of what the constructors made, and runs them from there)
	std::uintptr_t constructors;
	std::uint32_t constructor_count;
	std::uintptr_t destructors;
	std::uint32_t destructor_count;
	bool is_constructed;	// construct() ran: unload() runs the destructors
};

// False if the image isn't an acceptable module, an import isn't
// registered (unresolved names it) or memory runs out
QOS_CALL bool load(const void *image, std::uint32_t size, Module &module, symbols::Unresolved &unresolved);
// Call the module's qos_module() and check the ModuleInfo it returns;
// nullptr if anything in it is wrong
QOS_CALL const module_api::ModuleInfo *describe(const Module &module);
// Run its constructors, in order, once: after load(), before describe()
// and its init()
QOS_CALL void construct(Module &module);
// Its destructors in reverse order (if construct() ran), then its memory freed
QOS_CALL void unload(const Module &module);

} // namespace qos::module
