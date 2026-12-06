#pragma once

// For user programs (Src/user/): system calls for testing the kernel.

#include "qos/runtime/system_call.h"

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
inline std::uint32_t debug_symbols()
{
	return system_call(syscall::DEBUG_SYMBOLS);
}

} // namespace qos::runtime
