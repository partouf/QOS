// A program's call of a module export (INT 0x81): its argument words
// copied from the caller, checked against the export's signature, then the
// export's invoke (export_calls.cpp)
#pragma once

#include "qos/abi/syscall.h"

#include <cstdint>

namespace qos::symbols::detail {

// The call in frame carried out: the export's result, or syscall::ERROR
std::uintptr_t module_call(const qos::syscall::Frame &frame);

} // namespace qos::symbols::detail
