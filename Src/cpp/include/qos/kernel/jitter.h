#pragma once
// Noise from the TSC's jitter against the HPET (QKernel only,
// Src/cpp/kernel/randomness/jitter.cpp, Docs/Random.md): two clocks from different
// crystals, the lowest bits of the TSC cycles across a span of HPET ticks
// wandering with their phase noise. SAMPLES samples, checked for health
// (NIST SP 800-90B's repetition count and adaptive proportion tests),
// conditioned with BLAKE2b into a seed. Measured on the E-350: about 2.7
// bits of min-entropy per sample; credited: 0.5, so SAMPLES carries eight
// times the 256 bits a seed needs.
#include "qos/qos.h"

#include <cstdint>
#include <span>

namespace qos::jitter {

constexpr std::uint32_t SAMPLES = 4096;
constexpr std::uint32_t SPAN = 64;		// HPET ticks per sample: 4.5 us at 14.318 MHz
constexpr std::uint32_t SEED_BYTES = 32;

enum class Harvest : std::uint32_t {
	SEEDED,		// seed filled
	NO_HPET,	// hpet::start() found none
	STUCK,		// the HPET stopped counting
	UNHEALTHY,	// a health test failed: too little noise
};

// SAMPLES samples into seed (about 18 ms on the E-350); interrupts off
// for a part of them at a time. Every sample is wiped afterwards.
QOS_CALL Harvest harvest(std::span<std::uint8_t, SEED_BYTES> seed);

} // namespace qos::jitter
