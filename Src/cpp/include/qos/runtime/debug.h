#pragma once

// For user programs (Src/user/): system calls for testing the kernel.

#include <cstdint>

namespace qos::runtime {

// Switched off: programs print through qos::runtime::stream::out() / err()
// (qos/runtime/stream.h), which go through the module channels (redirectable, and
// copied to the serial port). DEBUG_PRINT itself still exists in the
// kernel (qos/abi/syscall.h); put this back when something really needs to
// bypass the streams.
//
// inline std::uint32_t debug_print(const std::string_view text)
// {
// 	return system_call(syscall::DEBUG_PRINT, reinterpret_cast<std::uintptr_t>(text.data()), text.size());
// }

// For testing only, see DEBUG_SYMBOLS in qos/abi/syscall.h
std::uint32_t debug_symbols();

// For debugging only, see DEBUG_PAGES in qos/abi/syscall.h: the address
// space of the program with this number (0: this one) on QKernel's output
// (terminal 0, the serial port); false if none runs with that number
bool debug_pages(std::uint32_t number = 0);

} // namespace qos::runtime
