#pragma once

// For user programs (Src/user/): a system call, INT 0x80 with the number in
// EAX and up to three arguments in EBX, ECX, EDX; the result comes back in
// EAX. A 64-bit program (the 64-bit image, Docs/LongMode.md): RAX, and
// RDI, RSI, RDX, as a System V call has them. See qos/abi/syscall.h for the numbers and what they do. The other
// qos/runtime/ headers wrap the calls a program needs (program.h, heap.h,
// events.h, module_call.h, debug.h): use those. In Src/user/runtime/
// (system_call.cpp), like the others' functions.

#include "qos/abi/syscall.h"

#include <cstdint>

namespace qos::runtime {

std::uintptr_t system_call(std::uintptr_t number, std::uintptr_t a = 0, std::uintptr_t b = 0, std::uintptr_t c = 0);

} // namespace qos::runtime
