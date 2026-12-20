// The jitter harvest (qos/kernel/jitter.h). A sample is the TSC cycles
// between two moments SPAN HPET ticks apart; its low byte is what the
// health tests look at (NIST SP 800-90B 4.4), with the credited 0.5 bit
// per sample (H) and a false alarm chance of 2^-20:
//   - repetition count: the same low byte REPETITION_CUTOFF times in a
//     row (1 + 20 / H) means the source is stuck;
//   - adaptive proportion: the first low byte of a window of WINDOW
//     samples coming back PROPORTION_CUTOFF times in it (the binomial
//     bound for p = 2^-H) means far less noise than credited.
// Seen on the E-350: the most common low byte 646 times in 4096 (81 in a
// window of 512). Stalls of up to about 184 us (the BIOS's system
// management interrupts) are samples like any other. All samples go
// through BLAKE2b (Monocypher), healthy or not; a failed test gives no
// seed.
#include "qos/kernel/jitter.h"

#include "qos/interrupts.h"
#include "qos/kernel/hpet.h"
#include "../../../third_party/monocypher/src/monocypher.h"

#include <x86gprintrin.h>	// __rdtsc; not <x86intrin.h>, which wants malloc (see Src/cpp/common/cpu_random.cpp)

#include <cstdint>
#include <span>

namespace qos::jitter::detail {

constexpr std::uint32_t REPETITION_CUTOFF = 41;
constexpr std::uint32_t WINDOW = 512;
constexpr std::uint32_t PROPORTION_CUTOFF = 418;
constexpr std::uint32_t SAMPLES_PER_PART = 256;	// interrupts off for about 1.2 ms at a time
constexpr std::uint64_t STUCK_CYCLES = 1u << 26;	// tens of ms without the HPET moving

constinit std::uint32_t samples[SAMPLES];	// .bss: 16KB, wiped after each harvest

// SAMPLES_PER_PART samples from samples[first] on, interrupts off; false
// if the HPET stops moving
bool take_part(const std::uint32_t first)
{
	const qos::interrupts::Off off;
	std::uint32_t start = hpet::counter();
	std::uint64_t then = __rdtsc();
	for (std::uint32_t i = first; i < first + SAMPLES_PER_PART; ++i) {
		while (hpet::counter() - start < SPAN) {
			if (__rdtsc() - then > STUCK_CYCLES) {
				return false;
			}
		}
		const std::uint64_t now = __rdtsc();
		samples[i] = static_cast<std::uint32_t>(now - then);
		then = now;
		start += SPAN;
	}
	return true;
}

bool passes_repetition_count()
{
	std::uint32_t run = 1;
	for (std::uint32_t i = 1; i < SAMPLES; ++i) {
		run = (samples[i] & 0xFF) == (samples[i - 1] & 0xFF) ? run + 1 : 1;
		if (run >= REPETITION_CUTOFF) {
			return false;
		}
	}
	return true;
}

bool passes_adaptive_proportion()
{
	for (std::uint32_t window = 0; window + WINDOW <= SAMPLES; window += WINDOW) {
		const auto first = samples[window] & 0xFF;
		std::uint32_t count = 0;
		for (std::uint32_t i = window; i < window + WINDOW; ++i) {
			count += (samples[i] & 0xFF) == first ? 1 : 0;
		}
		if (count >= PROPORTION_CUTOFF) {
			return false;
		}
	}
	return true;
}

} // namespace qos::jitter::detail

namespace qos::jitter {

QOS_CALL Harvest harvest(const std::span<std::uint8_t, SEED_BYTES> seed)
{
	if (!hpet::is_running()) {
		return Harvest::NO_HPET;
	}
	for (std::uint32_t first = 0; first < SAMPLES; first += detail::SAMPLES_PER_PART) {
		if (!detail::take_part(first)) {
			crypto_wipe(detail::samples, sizeof(detail::samples));
			return Harvest::STUCK;
		}
	}
	const bool is_healthy = detail::passes_repetition_count() && detail::passes_adaptive_proportion();
	if (is_healthy) {
		crypto_blake2b(seed.data(), seed.size(), reinterpret_cast<const std::uint8_t *>(detail::samples),
			sizeof(detail::samples));
	}
	crypto_wipe(detail::samples, sizeof(detail::samples));
	return is_healthy ? Harvest::SEEDED : Harvest::UNHEALTHY;
}

} // namespace qos::jitter
