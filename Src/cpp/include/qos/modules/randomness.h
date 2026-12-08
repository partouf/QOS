#pragma once
// The interface of QKernel's module randomness (Src/cpp/kernel/
// randomness_module.cpp, Docs/Random.md): random bytes for modules and
// programs, from a ChaCha20 generator seeded at boot with BLAKE2b over the
// TSC's jitter against the HPET and the processor's RDSEED/RDRAND where it
// has them, reseeded as it goes. Plain C++: it needs nothing from QOS.
// (Not "random": that clashes with C's random() from <stdlib.h>.)
#include <span>

namespace randomness {

// randomness::fill(out) -> whether out is now filled with random bytes;
// false if there was nothing to seed the generator with (no HPET, no
// RDSEED/RDRAND, or the noise failed its health tests). Any size; open to
// programs.
[[nodiscard]] bool fill(std::span<char> out);

} // namespace randomness
