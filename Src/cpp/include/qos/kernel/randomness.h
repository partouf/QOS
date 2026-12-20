#pragma once
// QKernel's side of the module randomness (Src/cpp/kernel/randomness/randomness.cpp;
// interface qos/modules/randomness.h, Docs/Random.md): the generator,
// ChaCha20 with fast key erasure (each request replaces the key by fresh
// keystream first), seeded by BLAKE2b over the jitter harvest
// (qos/kernel/jitter.h) and RDSEED/RDRAND where there are, reseeded every
// RESEED_BYTES of output.
#include "qos/qos.h"
#include "qos/kernel/jitter.h"

#include <cstdint>
#include <span>

namespace qos::randomness {

constexpr std::uint32_t RESEED_BYTES = 1024 * 1024;

// What the generator was seeded from
struct Seeded {
	jitter::Harvest jitter;	// SEEDED if the harvest went into the seed
	bool hardware;		// RDSEED/RDRAND bytes went in
	bool is_seeded() const { return jitter == jitter::Harvest::SEEDED || hardware; }
};

// Start the HPET and seed the generator; once, at boot, before the exports
// are registered
QOS_CALL Seeded init();

// out filled with random bytes; false if never seeded
QOS_CALL bool fill(std::span<char> out);

// A random number in [0, bound) (the bias of a 32-bit multiply: under
// bound / 2^32); 0 if never seeded or bound is 0. For placing memory at
// random (qos/kernel/program.h, linker.cpp)
QOS_CALL std::uint32_t below(std::uint32_t bound);

// Register fill as QKernel's module randomness (randomness_module.cpp)
QOS_CALL bool register_exports();

} // namespace qos::randomness
