#pragma once
// Random bytes from the processor's generators (Src/cpp/common/cpu_random.cpp),
// for ring 0 code that links it (QKernel's module randomness, part of its
// seed, Docs/Random.md):
//   - RDRAND (CPUID leaf 1, ECX bit 30): the output of the processor's
//     DRBG, what /dev/urandom gives;
//   - RDSEED (CPUID leaf 7, EBX bit 18): the conditioned output of the
//     entropy source itself, meant for seeding; slower, runs dry under
//     load: what /dev/random gives.
// Each falls back to the other when the processor has only one. Programs
// have getentropy (libposix) instead.
#include <span>

namespace qos::cpu_random {

enum class Quality {
	GENERATOR,	// RDRAND first
	SEED,		// RDSEED first
};

// out filled with random bytes: false if the processor has neither
// instruction, or one kept failing (retried as Intel advises)
bool fill(std::span<char> out, Quality quality);

} // namespace qos::cpu_random
