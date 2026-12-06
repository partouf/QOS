// errno for programs: glibc's <errno.h> (used for its names) makes errno
// (*__errno_location ()), so the library defines that. One per program
// (no threads yet).
#include <errno.h>

namespace qos::posix::detail {

int error_number;

} // namespace qos::posix::detail

extern "C" int *__errno_location() noexcept
{
	return &qos::posix::detail::error_number;
}
