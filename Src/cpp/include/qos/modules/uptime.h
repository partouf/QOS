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

// uptime::nap(microseconds): rest this processor about that long (at most
// 0.1 s), or less if an interrupt comes, for a module waiting on something
// that may take a while (a network packet): halted rather than spinning.
// On a shared core (Docs/Cooperative.md) with other programs it gives the
// core to them instead. On the boot processor only a pause. Hold no lock
// when calling it.
void nap(std::uint32_t microseconds);

} // namespace uptime
