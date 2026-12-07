#pragma once

// The interface of QKernel's module uptime (Src/cpp/kernel/uptime_module.cpp,
// kernel side qos/kernel/clock.h): the monotonic clock for modules
// (timeouts; programs have the system call CLOCK). Plain C++: it needs
// nothing from QOS. Modules only. (Not "clock": that is the C library's
// clock() in hosted code.)
//
//   const auto start = uptime::milliseconds();
//   while (uptime::milliseconds() - start < 1000) { ... }	// wraps safely

#include <cstdint>

namespace uptime {

// uptime::milliseconds() -> milliseconds since QKernel started, modulo 2^32
// (it wraps after 49 days: compare differences, as above)
std::uint32_t milliseconds();

} // namespace uptime
