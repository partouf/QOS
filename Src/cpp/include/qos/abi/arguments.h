#pragma once

// How a program gets its name and arguments: the layout QKernel writes at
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
//   Block
//   pointer to the Block     <- _start's parameter
//   0                        <- ESP: a return address, as if _start(block)
//                               had been called
//
// Each text is described by an Argument (size + address: a std::string_view
// of our own, because std::string_view's layout belongs to the library);
// the '\0' only makes it usable as a C string too, size is what counts.

#include <cstdint>

namespace qos::arguments {

struct Argument {
	std::uint32_t size;	// bytes, without the '\0'
	std::uint32_t data;	// address of the first byte
};
static_assert(sizeof(Argument) == 8);

struct Block {
	Argument name;		// the path the program was started as, "bin/ls"
	std::uint32_t count;	// arguments, not counting the name
	std::uint32_t list;	// address of Argument[count]
};
static_assert(sizeof(Block) == 16);

// Limits: everything written (texts, list, block and the two words) fits
// in MAX_BYTES; at most MAX_COUNT arguments. More refuses the program.
constexpr std::uint32_t MAX_BYTES = 4096;
constexpr std::uint32_t MAX_COUNT = 64;

} // namespace qos::arguments
