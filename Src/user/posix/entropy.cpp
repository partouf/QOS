// getentropy (<unistd.h>) on the processor's random number generators, 32
// bits at a time:
//   - RDSEED (CPUID leaf 7, EBX bit 18), when there is one: the conditioned
//     output of the entropy source itself, meant for seeding generators
//     (which is what getentropy is for, OpenSSL's DRBG among them). It
//     runs dry under load, so as Intel advises a value is retried with a
//     pause in between, up to SEED_RETRY_LIMIT times.
//   - Otherwise RDRAND (CPUID leaf 1, ECX bit 30), the output of the
//     processor's DRBG; as Intel's manual suggests, up to RAND_RETRY_LIMIT
//     tries, failing that often means the generator is broken.
// EIO when the limit is reached, ENOSYS without either instruction.
#include <cpuid.h>
#include <errno.h>
#include <immintrin.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace qos::posix::entropy::detail {

constexpr int SEED_RETRY_LIMIT = 100;
constexpr int RAND_RETRY_LIMIT = 10;
constexpr std::size_t MAX_LENGTH = 256;	// POSIX: at most 256 bytes per call

enum class Source { NONE, RDSEED, RDRAND };

Source source()
{
	unsigned int eax, ebx, ecx, edx;
	if (__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx) != 0 && (ebx & bit_RDSEED) != 0) {
		return Source::RDSEED;
	}
	if (__get_cpuid(1, &eax, &ebx, &ecx, &edx) != 0 && (ecx & bit_RDRND) != 0) {
		return Source::RDRAND;
	}
	return Source::NONE;
}

[[gnu::target("rdseed")]] bool seed_32(std::uint32_t &value)
{
	for (int attempt = 0; attempt < SEED_RETRY_LIMIT; ++attempt) {
		unsigned int seed;
		if (_rdseed32_step(&seed) != 0) {
			value = seed;
			return true;
		}
		_mm_pause();
	}
	return false;
}

[[gnu::target("rdrnd")]] bool random_32(std::uint32_t &value)
{
	for (int attempt = 0; attempt < RAND_RETRY_LIMIT; ++attempt) {
		unsigned int random;
		if (_rdrand32_step(&random) != 0) {
			value = random;
			return true;
		}
	}
	return false;
}

} // namespace qos::posix::entropy::detail

int getentropy(void *buffer, const size_t length)
{
	namespace detail = qos::posix::entropy::detail;
	if (length > detail::MAX_LENGTH) {
		errno = EINVAL;
		return -1;
	}
	const auto source = detail::source();
	if (source == detail::Source::NONE) {
		errno = ENOSYS;
		return -1;
	}
	auto *out = static_cast<unsigned char *>(buffer);
	for (std::size_t done = 0; done < length;) {
		std::uint32_t value;
		const bool got = source == detail::Source::RDSEED ? detail::seed_32(value) : detail::random_32(value);
		if (!got) {
			errno = EIO;
			return -1;
		}
		const std::size_t piece = length - done < sizeof(value) ? length - done : sizeof(value);
		std::memcpy(out + done, &value, piece);
		done += piece;
	}
	return 0;
}
