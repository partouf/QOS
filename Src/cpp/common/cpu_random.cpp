// Random bytes from RDRAND and RDSEED (qos/cpu_random.h), 32 bits at a time
// (QOS is 32-bit). <x86gprintrin.h>: the intrinsics that use only
// general-purpose registers; <immintrin.h> would also bring the SSE
// headers, whose _mm_malloc wants malloc, which QKernel hasn't. Retries as Intel's manual advises: RDRAND up to 10
// times (failing that often means the generator is broken), RDSEED up to
// 100 with a pause in between (it runs dry under load).
#include "qos/cpu_random.h"

#include "qos/memory.h"

#include <cpuid.h>
#include <x86gprintrin.h>

#include <cstdint>
#include <span>

namespace qos::cpu_random::detail {

constexpr int RAND_RETRY_LIMIT = 10;
constexpr int SEED_RETRY_LIMIT = 100;

bool has_rdrand()
{
	unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
	return __get_cpuid(1, &eax, &ebx, &ecx, &edx) != 0 && (ecx & bit_RDRND) != 0;
}

bool has_rdseed()
{
	unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
	return __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx) != 0 && (ebx & bit_RDSEED) != 0;
}

[[gnu::target("rdrnd")]] bool random_32(std::uint32_t &value)
{
	for (int attempt = 0; attempt < RAND_RETRY_LIMIT; ++attempt) {
		unsigned int random = 0;
		if (_rdrand32_step(&random) != 0) {
			value = random;
			return true;
		}
	}
	return false;
}

[[gnu::target("rdseed")]] bool seed_32(std::uint32_t &value)
{
	for (int attempt = 0; attempt < SEED_RETRY_LIMIT; ++attempt) {
		unsigned int seed = 0;
		if (_rdseed32_step(&seed) != 0) {
			value = seed;
			return true;
		}
		__pause();
	}
	return false;
}

} // namespace qos::cpu_random::detail

namespace qos::cpu_random {

bool fill(const std::span<char> out, const Quality quality)
{
	const bool rdrand = detail::has_rdrand();
	const bool rdseed = detail::has_rdseed();
	if (!rdrand && !rdseed) {
		return false;
	}
	const bool use_seed = rdseed && (quality == Quality::SEED || !rdrand);
	for (std::size_t done = 0; done < out.size();) {
		std::uint32_t value = 0;
		if (!(use_seed ? detail::seed_32(value) : detail::random_32(value))) {
			return false;
		}
		const std::size_t piece = out.size() - done < sizeof(value) ? out.size() - done : sizeof(value);
		memcpy(out.data() + done, &value, piece);
		done += piece;
	}
	return true;
}

} // namespace qos::cpu_random
