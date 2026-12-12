// The generator (qos/kernel/randomness.h). One 32-byte key under one lock;
// a request is answered in parts of PART_BYTES, each from the key's
// ChaCha20 keystream: the first 32 bytes (block 0) become the next key,
// the output comes from block 1 on, so the key that made any output is
// gone once it has been given (backtracking resistance). The nonce is
// always 0: no key is used twice. A seed (at boot, then every RESEED_BYTES
// of output) is BLAKE2b over the old key, a jitter harvest and RDSEED/
// RDRAND bytes, whichever there are; harvesting happens outside the
// generator's lock (it takes about 18 ms), under one of its own (the
// harvest's samples are shared).
#include "qos/kernel/randomness.h"

#include "qos/cpu_random.h"
#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/kernel/hpet.h"
#include "../../../third_party/monocypher/src/monocypher.h"

#include <cstdint>
#include <span>

namespace qos::randomness::detail {

constexpr std::uint32_t KEY_BYTES = 32;
constexpr std::uint32_t PART_BYTES = 4096;
constexpr std::uint8_t NONCE[12] = {};

constinit SpinLock lock;		// the key and the counts
constinit std::uint8_t key[KEY_BYTES] = {};
constinit bool is_seeded = false;
constinit std::uint32_t since_seed = 0;	// bytes given since the last seed
constinit SpinLock harvest_lock;	// one harvest at a time

// Fresh material for a seed: the jitter harvest and hardware bytes, as far
// as there are
Seeded gather(std::uint8_t (&from_jitter)[KEY_BYTES], std::uint8_t (&from_hardware)[KEY_BYTES])
{
	const SpinLock::HoldKeepingInterrupts hold{harvest_lock};
	Seeded seeded{};
	seeded.jitter = jitter::harvest(from_jitter);
	seeded.hardware = cpu_random::fill(std::span<char>{reinterpret_cast<char *>(from_hardware), KEY_BYTES},
		cpu_random::Quality::SEED);
	return seeded;
}

// Mix fresh material into the key (with the old key: a weak harvest can
// only add); the lock is held
void mix(const Seeded &seeded, const std::uint8_t (&from_jitter)[KEY_BYTES], const std::uint8_t (&from_hardware)[KEY_BYTES])
{
	crypto_blake2b_ctx context;
	crypto_blake2b_init(&context, KEY_BYTES);
	crypto_blake2b_update(&context, key, KEY_BYTES);
	if (seeded.jitter == jitter::Harvest::SEEDED) {
		crypto_blake2b_update(&context, from_jitter, KEY_BYTES);
	}
	if (seeded.hardware) {
		crypto_blake2b_update(&context, from_hardware, KEY_BYTES);
	}
	crypto_blake2b_final(&context, key);
	is_seeded = true;
	since_seed = 0;
}

// Harvest, then mix it in; what it was seeded from
Seeded seed()
{
	std::uint8_t from_jitter[KEY_BYTES] = {};
	std::uint8_t from_hardware[KEY_BYTES] = {};
	const auto seeded = gather(from_jitter, from_hardware);
	if (seeded.is_seeded()) {
		const SpinLock::Hold hold{lock};
		mix(seeded, from_jitter, from_hardware);
	}
	crypto_wipe(from_jitter, sizeof(from_jitter));
	crypto_wipe(from_hardware, sizeof(from_hardware));
	return seeded;
}

// One part of a request from the key, which is replaced first; the lock is held
void generate(const std::span<char> out)
{
	std::uint8_t next[KEY_BYTES];
	crypto_chacha20_ietf(next, nullptr, KEY_BYTES, key, NONCE, 0);
	crypto_chacha20_ietf(reinterpret_cast<std::uint8_t *>(out.data()), nullptr, out.size(), key, NONCE, 1);
	memcpy(key, next, KEY_BYTES);
	crypto_wipe(next, sizeof(next));
	since_seed += static_cast<std::uint32_t>(out.size());
}

} // namespace qos::randomness::detail

namespace qos::randomness {

QOS_CALL Seeded init()
{
	hpet::start();
	return detail::seed();
}

QOS_CALL bool fill(const std::span<char> out)
{
	bool is_due = false;
	{
		const SpinLock::Hold hold{detail::lock};
		if (!detail::is_seeded) {
			return false;
		}
		is_due = detail::since_seed >= RESEED_BYTES;
	}
	if (is_due) {
		detail::seed();	// a failed reseed leaves the key as it was
	}
	for (std::size_t done = 0; done < out.size();) {
		const std::size_t part = out.size() - done < detail::PART_BYTES ? out.size() - done : detail::PART_BYTES;
		const SpinLock::Hold hold{detail::lock};
		detail::generate(out.subspan(done, part));
		done += part;
	}
	return true;
}

QOS_CALL std::uint32_t below(const std::uint32_t bound)
{
	std::uint32_t value = 0;
	if (bound == 0 || !fill(std::span<char>{reinterpret_cast<char *>(&value), sizeof(value)})) {
		return 0;
	}
	return static_cast<std::uint32_t>((std::uint64_t{value} * bound) >> 32);
}

} // namespace qos::randomness
