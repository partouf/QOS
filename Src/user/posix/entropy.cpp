// getentropy (<unistd.h>) from QKernel's module randomness
// (Docs/Random.md): a ChaCha20 generator seeded from the TSC's jitter
// against the HPET and RDSEED/RDRAND where there are, so it works on
// processors without RDRAND too (the E-350). At most 256 bytes per call,
// as POSIX says (EINVAL); EIO if the module has no seed.
//
// A file of its own, so that only programs that call getentropy (or
// picolibc's arc4random, which does) link it and import randomness: an
// import in an object every program links would make every program need
// the module, even where --gc-sections drops the function. A weak
// reference alone (OpenSSL's seeding) doesn't pull this object out of
// libposix.a; OpenSSL then reads /dev/urandom, the same source.
#include <errno.h>
#include <unistd.h>

#include "qos/modules/randomness.h"

#include <cstddef>
#include <span>

namespace qos::posix::entropy::detail {

constexpr std::size_t MAX_LENGTH = 256;

} // namespace qos::posix::entropy::detail

int getentropy(void *buffer, const size_t length)
{
	namespace detail = qos::posix::entropy::detail;
	if (length > detail::MAX_LENGTH) {
		errno = EINVAL;
		return -1;
	}
	if (length != 0 && !randomness::fill(std::span<char>{static_cast<char *>(buffer), length})) {
		errno = EIO;
		return -1;
	}
	return 0;
}
