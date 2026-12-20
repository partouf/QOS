#pragma once

// The 8254 programmable interval timer (QKernel, Src/cpp/kernel/time/pit.cpp),
// only as a stopwatch of known speed: channel 2 (the speaker's, with its
// gate and output on port 0x61, so it can be started and read without an
// interrupt) counts down once at FREQUENCY. The LAPIC timer's speed isn't
// reported, so apic::start_timer measures it against this.

#include "qos/qos.h"

#include <cstdint>

namespace qos::pit {

constexpr std::uint32_t FREQUENCY = 1193182;	// Hz

// Count down count / FREQUENCY seconds (count 1..65535) on channel 2,
// starting now; the speaker stays off
QOS_CALL void start_countdown(std::uint16_t count);

// Whether the countdown has reached 0
QOS_CALL bool countdown_done();

} // namespace qos::pit
