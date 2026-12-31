#pragma once

// The interface of QKernel's module uptime (Src/cpp/kernel/modules/uptime_module.cpp,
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

// uptime::utc_seconds() -> the wall-clock time, seconds since 1970-01-01
// 00:00:00 UTC (POSIX time: the RTC's at boot, or what was set since;
// enough until 2106), for what a module stamps with it (FAT's file times);
// 0 if QKernel doesn't know the time (the RTC couldn't be read)
std::uint32_t utc_seconds();

// uptime::nap(microseconds): rest this processor about that long (at most
// 0.1 s), or less if an interrupt comes, for a module waiting on something
// that may take a while (a network packet): halted rather than spinning.
// On a shared core (Docs/Cooperative.md) with other programs it gives the
// core to them instead. On the boot processor only a pause. Hold no lock
// when calling it.
void nap(std::uint32_t microseconds);

// A module's function that the boot processor runs (every_tick,
// in_background): exports take numbers, so its address goes as one
// (the overloads below)
using Function = void (*)(std::uintptr_t argument);

// uptime::every_tick(function, argument) -> whether function(argument) now
// runs on every timer tick of the boot processor (100 per second), for
// good: a driver without interrupts polls its device there. function is
// a Function's address. It runs inside
// the timer interrupt, interrupts off: short, never waiting (no nap), and
// only taking locks with qos::SpinLock::Hold. At most 16 in all.
[[nodiscard]] bool every_tick(std::uintptr_t function, std::uintptr_t argument);

[[nodiscard]] inline bool every_tick(const Function function, const std::uintptr_t argument)
{
	return uptime::every_tick(reinterpret_cast<std::uintptr_t>(function), argument);
}

// uptime::in_background(function, argument) -> whether function(argument)
// now runs on the boot processor between the system calls it carries out,
// for good: at least every timer tick, outside the interrupt, interrupts
// on, so it may wait on a device (ata writes its cached sectors back
// there). The boot processor may be in the middle of a call that holds a
// lock: take locks only with try_lock, and come back at the next tick if
// one is taken. At most 16 in all (apart from every_tick's).
[[nodiscard]] bool in_background(std::uintptr_t function, std::uintptr_t argument);

[[nodiscard]] inline bool in_background(const Function function, const std::uintptr_t argument)
{
	return uptime::in_background(reinterpret_cast<std::uintptr_t>(function), argument);
}

} // namespace uptime
