#pragma once

// The real-time clock (QKernel, Src/cpp/kernel/rtc.cpp): the battery-backed
// clock in the CMOS (ports 0x70/0x71), the only source of the date until
// there is a network. Read once at boot by qos::clock, written when the
// time is set (clock::set_utc); it counts whole
// seconds and is taken to be UTC (as Linux does; QEMU's default -rtc
// base=utc). Only on the boot processor (the CMOS index and data ports are
// one pair).

#include "qos/qos.h"

#include <cstdint>

namespace qos::rtc {

struct DateTime {
	std::uint32_t year;	// e.g. 2026
	std::uint32_t month;	// 1..12
	std::uint32_t day;	// 1..31
	std::uint32_t hour;	// 0..23
	std::uint32_t minute;	// 0..59
	std::uint32_t second;	// 0..59
	bool century_from_acpi;	// the century came from the register the FADT names (else 20xx)
};

// Read the clock: waits until it isn't updating and reads until two reads
// agree; decodes BCD and 12-hour values. False if it doesn't settle or the
// values are out of range.
QOS_CALL bool read(DateTime &time);

// Set the clock to time (whole seconds), in the format it already uses
// (BCD or binary, 12- or 24-hour), the century too where the FADT names
// its register; updates are halted meanwhile (status B's SET). False if
// time is out of range: not a valid date, before 1970, or outside 2000 to
// 2099 when there is no century register.
QOS_CALL bool write(const DateTime &time);

} // namespace qos::rtc
