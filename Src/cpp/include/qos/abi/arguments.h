#pragma once

// How a program gets its name and arguments, and the libraries it was
// linked with: the layout QKernel writes at
// the top of a new program's stack (qos::program::load) and the program's
// runtime reads (Src/user/runtime/crt0.cpp; programs use
// qos::runtime::arguments() and qos::runtime::program_name() from qos/runtime/program.h).
// Plain C++, shared by both.
//
// From STACK_TOP downwards:
//
//   the texts: the name, then every argument, each followed by '\0'
//   (padding to 16 bytes)
//   Argument list[count]
//   Library libraries[library_count]
//   Block
//   pointer to the Block     <- _start's parameter
//   0                        <- ESP: a return address, as if _start(block)
//                               had been called
//
// Each text is described by an Argument (size + address: a std::string_view
// of our own, because std::string_view's layout belongs to the library);
// the '\0' only makes it usable as a C string too, size is what counts.
//
// Libraries: the shared libraries QKernel loaded and linked for the
// program (qos/kernel/linker.h), in the order their constructors run
// (a library after the ones it needs). QKernel never runs a program's
// code: the program's _start (Src/user/runtime/crt0.cpp) runs each one's
// init array before the program's, and their fini arrays (in reverse) at
// the exit.

#include <cstdint>

namespace qos::arguments {

struct Argument {
	std::uint32_t size;	// bytes, without the '\0'
	std::uint32_t data;	// address of the first byte
};
static_assert(sizeof(Argument) == 8);

// One shared library's constructors and destructors: arrays of function
// addresses
struct Library {
	std::uintptr_t init_array;	// address of void (*)()[init_count]
	std::uint32_t init_count;
	std::uintptr_t fini_array;	// address of void (*)()[fini_count], run back to front
	std::uint32_t fini_count;
};
static_assert(sizeof(Library) == (sizeof(void *) == 8 ? 32 : 16));

struct Block {
	Argument name;		// the path the program was started as, "bin/ls"
	std::uint32_t count;	// arguments, not counting the name
	std::uint32_t list;	// address of Argument[count]
	std::uint32_t library_count;
	std::uint32_t libraries;	// address of Library[library_count]
	std::uint32_t parent;	// the number of the program that started it (RUN), 0 if none did (a module, the kernel)
	std::uint32_t clearance;	// the clearance it runs with (programs::CLEARANCE_...: what fs lets it change, Docs/FileSys.txt)
	// Random bytes for the program's start (as Linux's AT_RANDOM): its stack
	// protector's canary (Src/user/runtime/stack_protector.cpp); all zero if
	// QKernel's generator had no seed
	std::uint32_t random[4];
};
static_assert(sizeof(Block) == 48);

// Limits: everything written (texts, lists, the libraries, block and the
// two words) fits in MAX_BYTES; at most MAX_COUNT arguments. More refuses
// the program. (The libraries have no count of their own: each takes
// sizeof(Library) of MAX_BYTES.)
constexpr std::uint32_t MAX_BYTES = 4096;
constexpr std::uint32_t MAX_COUNT = 64;

} // namespace qos::arguments
