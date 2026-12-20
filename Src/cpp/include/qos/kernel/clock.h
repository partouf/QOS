#pragma once

// Time (QKernel, Src/cpp/kernel/time/clock.cpp): two clocks in nanoseconds.
//
//   monotonic(): since init(), never jumps; for intervals and (later)
//                timers and deadlines
//   utc():       since 1970-01-01 00:00:00 UTC (POSIX time: no leap
//                seconds), the RTC's time at init() plus monotonic();
//                set_utc() moves it (monotonic() never moves)
//
// Both count with the TSC, whose rate init() measures against the PIT,
// when the processor has one (else the timer ticks, 10 ms each). The RTC
// is read once and only gives whole seconds, so utc() is off by less than
// a second from the start. Callable on every processor once init() has
// run (before the APs start): only rdtsc and values that don't change.

#include "qos/qos.h"

#include <cstdint>

namespace qos::clock {

constexpr std::int64_t NANOSECONDS_PER_SECOND = 1000000000;

enum class Source : std::uint8_t {
	NONE,		// before init()
	TSC,		// rdtsc, measured against the PIT
	TICKS,		// the LAPIC timer's ticks (no TSC, or it couldn't be measured)
};

// Measure the TSC, read the RTC, start both clocks; prints one line
QOS_CALL void init();

QOS_CALL std::int64_t monotonic();
QOS_CALL std::int64_t utc();

QOS_CALL Source source();
QOS_CALL std::uint32_t tsc_khz();	// the TSC's measured rate; 0 without TSC
QOS_CALL bool has_utc();		// whether the RTC could be read or the time was set (else utc() starts at 1970)

// Set utc() to utc_time (nanoseconds since 1970) from now on, a step (no
// slewing yet), and the RTC to it (whole seconds) so the next boot starts
// there; monotonic() and what counts on it (timeouts, naps) don't move.
// False if utc_time is negative (nothing changed) or the RTC couldn't take
// it (utc() is set all the same). On the boot processor (the RTC's ports).
QOS_CALL bool set_utc(std::int64_t utc_time);

// Register QKernel's module uptime (qos/modules/uptime.h)
QOS_CALL bool register_exports();

// Print the time as "YYYY-MM-DD HH:MM:SS.mmm UTC" (no newline)
QOS_CALL void print_utc(std::int64_t utc_time);

} // namespace qos::clock
