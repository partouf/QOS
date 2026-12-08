#pragma once
// QKernel's side of the module randomness (Src/cpp/kernel/randomness.cpp;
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

// Register fill as QKernel's module randomness (randomness_module.cpp)
QOS_CALL bool register_exports();

} // namespace qos::randomness
