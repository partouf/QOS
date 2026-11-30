#pragma once

// The kernel's registry of exported symbols, how user programs call them,
// and the trampolines they call through. The module side is in
// qos/module_api.h. Implemented so far (Src/cpp/kernel/symbols.cpp): the
// registry (register_module, lookup, find), the LOOKUP system call
// (syscall.cpp), calls through INT 0x81 with argument checks, and the
// trampoline template and writer (constexpr, checked with static_assert).
// Still design: writing and mapping the trampoline page, imports resolved
// at load time. Until then programs use qos::user::call(id, args...),
// whose stub leaves the stack exactly as a trampoline would.
//
// Principles
//   - A symbol is "module.export" ("testmod.add"). The registry keeps the
//     module's name and the export's name as two Names (text + length,
//     fixed at compile time), so a module can't export into another
//     module's namespace, and no full name is ever built or measured.
//     LOOKUP gets the length from the program (ECX), splits at the first
//     '.', and compares both parts: length first, then the bytes.
//   - Unique: a name is registered once. A module whose name or any of
//     whose exports already exists is refused as a whole.
//   - Immutable: entries are only ever added, never changed or removed. A
//     module that exports anything stays loaded forever. A symbol's Id
//     never changes and is never reused, and neither does its trampoline.
//     A changed function gets a new name next to the old one
//     ("testmod.add2").
//
// What happens when a module is loaded (qos::module::load, extended)
//   1. The module is placed and relocated as today (self-contained PIE,
//      only R_386_RELATIVE), code / rodata / RELRO made read-only.
//   2. The loader calls its entry point qos_module() (ring 0) and checks
//      the ModuleInfo it returns: inside the module, MAGIC and VERSION,
//      names valid (always lowercase, module_api::valid_name; checked
//      at compile time too, but a module file can't be trusted), export
//      names unique within the module, signatures well formed (count <= MAX_WORDS, a LENGTH right
//      after every USER_BUFFER and nowhere else), invokers inside the
//      module's code.
//   3. register_module(): all names checked against the registry first;
//      only if none exists are they all added, each with the next Id, and
//      each Id's trampoline written. Otherwise nothing is registered and
//      the module is unloaded again.
//   4. init(), if the module has one. If it fails, the module stays (its
//      symbols are already registered and immutable) but is marked
//      failed: calls to its exports return ERROR.
//
// How a user program calls an export
//   The program calls the export like any System V function: the compiler
//   pushes the arguments on the user stack and calls the symbol's
//   trampoline (see below), which does INT 0x81 with EAX = Id. Then:
//   1. The CPU switches to the program's kernel stack (TSS) and pushes the
//      user SS:ESP, EFLAGS, CS, EIP; the entry stub saves the registers.
//   2. The kernel looks the Id up (unknown: ERROR).
//   3. It copies the export's argument words (Signature::count) from the
//      user stack, user_esp + 4 onwards (above the trampoline's return
//      address), after checking that this range lies in user pages the
//      program may read. From here on only the copy is used.
//   4. It checks the copy against the signature: every USER_BUFFER +
//      LENGTH must lie entirely in user pages the program may read.
//   5. It calls the export's invoke(copy) in ring 0, on this kernel stack,
//      with the program's address space still active (so UserBuffers are
//      reachable). invoke() turns the words into the function's parameter
//      types and calls it.
//   6. The result goes back in EAX; IRET returns to the trampoline, whose
//      RET returns to the program.
//
// Concurrency (for when there is multitasking; today a call simply runs
// with interrupts disabled)
//   - The kernel isn't preempted during a module call: interrupts stay on
//     (timer, keyboard, disks keep working), but tasks only switch when
//     returning to ring 3 or when the module waits explicitly through a
//     kernel function.
//   - One lock per module: at most one call runs in a module at a time,
//     unless its ModuleInfo has the REENTRANT flag.
//   - Buffer contents can still be changed by another thread of the same
//     program during a call. Small UserBuffers may be copied into the
//     kernel first; otherwise a module must read each byte only once.
//
// Trampolines
//   One per symbol, TRAMPOLINE_SIZE bytes, generated from TRAMPOLINE_TEMPLATE
//   by make_trampoline(Id) when the symbol is registered:
//       B8 xx xx xx xx    mov eax, Id
//       CD 81             int 0x81
//       C3                ret
//   They live in one shared page at offset Id * TRAMPOLINE_SIZE. Because
//   Ids are never reused, a written trampoline never changes, so the same
//   page is mapped read-only (user) at TRAMPOLINES in every program's
//   address space. A program's import of a symbol resolves to
//   trampoline_address(Id).
//
// Example, user side (qos/user.h, planned):
//
//   // at run time, before imports resolved at load time exist:
//   const auto add = qos::user::lookup("testmod.add");	// Id, or ERROR
//   const auto five = qos::user::call<std::uint32_t(std::uint32_t, std::uint32_t)>(add, 2, 3);
//
//   // later, with imports resolved when the program is loaded:
//   extern "C" std::uint32_t testmod_add(std::uint32_t, std::uint32_t);	// -> trampoline
//   const auto five = testmod_add(2, 3);
//
//   const char data[] = {1, 2, 3};
//   testmod_checksum({reinterpret_cast<const std::uint8_t *>(data), 3});	// 6
//   testmod_checksum({reinterpret_cast<const std::uint8_t *>(0x100000), 16});	// ERROR: kernel memory

#include "qos/qos.h"
#include "qos/module_api.h"
#include "qos/syscall.h"

#include <array>
#include <cstdint>
#include <string_view>

namespace qos::symbols {

using Id = std::uint32_t;
constexpr Id NONE = 0xFFFFFFFF;

constexpr std::uint32_t MAX_SYMBOLS = 256;
// "module.export"
constexpr std::uint32_t MAX_FULL_NAME = module_api::MAX_MODULE_NAME + 1 + module_api::MAX_EXPORT_NAME;
constexpr std::uint8_t CALL_VECTOR = 0x81;

// The trampoline page, mapped read-only for ring 3 in every program's address
// space (in the user range, just below the program stacks)
constexpr std::uintptr_t TRAMPOLINES = 0xDFF00000;
constexpr std::uint32_t TRAMPOLINE_SIZE = 8;
static_assert(MAX_SYMBOLS * TRAMPOLINE_SIZE <= 4096, "all trampolines in one page");

using Trampoline = std::array<std::uint8_t, TRAMPOLINE_SIZE>;

// mov eax, <Id>; int 0x81; ret
constexpr Trampoline TRAMPOLINE_TEMPLATE = {
	0xB8, 0x00, 0x00, 0x00, 0x00,	// mov eax, imm32 (filled in)
	0xCD, CALL_VECTOR,		// int 0x81
	0xC3,				// ret
};
constexpr std::uint32_t TRAMPOLINE_ID_OFFSET = 1;	// where the imm32 goes

// The trampoline for symbol id: the template with id filled in (little-endian)
constexpr Trampoline make_trampoline(const Id id)
{
	Trampoline code = TRAMPOLINE_TEMPLATE;
	for (std::uint32_t i = 0; i < 4; ++i) {
		code[TRAMPOLINE_ID_OFFSET + i] = static_cast<std::uint8_t>(id >> (8 * i));
	}
	return code;
}

// Where a program calls symbol id
constexpr std::uintptr_t trampoline_address(const Id id)
{
	return TRAMPOLINES + id * TRAMPOLINE_SIZE;
}

static_assert(make_trampoline(0x12345678) == Trampoline{0xB8, 0x78, 0x56, 0x34, 0x12, 0xCD, 0x81, 0xC3});
static_assert(trampoline_address(3) == 0xDFF00018);

// Register every export of a module that passed the checks of step 2
// (module::describe): all or nothing, each export gets the next Id. False
// if a module with that name is registered, or the registry is full.
// Export names are unique within a module, so a unique module name makes
// every full name unique.
QOS_CALL bool register_module(const module_api::ModuleInfo &info);

// Id of "module.export", NONE if it doesn't exist
QOS_CALL Id lookup(std::string_view full_name);

// The export with this Id, nullptr if there is none
QOS_CALL const module_api::Export *find(Id id);

// Number of registered symbols (Ids 0 .. count() - 1)
QOS_CALL std::uint32_t count();

// Install the INT 0x81 gate (DPL 3). Later also the trampoline page.
QOS_CALL void init();

} // namespace qos::symbols

// INT 0x81 (entry in Src/include/syscall.inc): EAX = Id, the arguments on
// the user stack above the return address; result in EAX, ERROR (-1) for
// an unknown Id, a call from ring 0, or arguments that fail the checks
QOS_C_CALL void module_call_handler(qos::syscall::Frame *frame);
