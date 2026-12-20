// Resource limits (<sys/resource.h>): prlimit, getrlimit and setrlimit on
// the system call LIMITS (qos/abi/limits.h, qos/abi/syscall.h). A pid is
// a program's number (0: the caller); QKernel keeps the limits per program.
#include <errno.h>
#include <sys/resource.h>

#include "qos/abi/limits.h"
#include "qos/abi/syscall.h"
#include "qos/runtime/system_call.h"

#include <cstdint>

namespace qos::posix::resource::detail {

static_assert(RLIMIT_CPU == qos::limits::CPU && RLIMIT_FSIZE == qos::limits::FILE_SIZE
	&& RLIMIT_DATA == qos::limits::DATA && RLIMIT_STACK == qos::limits::STACK && RLIMIT_CORE == qos::limits::CORE
	&& RLIMIT_NOFILE == qos::limits::OPEN_FILES && RLIMIT_AS == qos::limits::ADDRESS_SPACE
	&& RLIMIT_NPROC == qos::limits::PROGRAMS && RLIMIT_NTHR == qos::limits::THREADS);
static_assert(RLIM_INFINITY == qos::limits::UNLIMITED);

int error_of(const std::uint32_t result)
{
	switch (result) {
	case qos::limits::NOT_ALLOWED:
		return EPERM;
	case qos::limits::NO_SUCH_PROGRAM:
		return ESRCH;
	case qos::limits::BAD_REQUEST:
		return EFAULT;
	default:
		return EINVAL;
	}
}

} // namespace qos::posix::resource::detail

int prlimit(const pid_t pid, const int resource, const struct rlimit *new_limit, struct rlimit *old_limit)
{
	if (pid < 0) {
		errno = ESRCH;
		return -1;
	}
	if (resource < 0) {
		errno = EINVAL;
		return -1;
	}
	qos::limits::Request request{};
	request.program = static_cast<std::uint32_t>(pid);
	request.resource = static_cast<std::uint32_t>(resource);
	if (new_limit != nullptr) {
		request.has_new_limit = 1;
		request.new_limit = {new_limit->rlim_cur, new_limit->rlim_max};
	}
	const auto result = qos::runtime::system_call(qos::syscall::LIMITS, reinterpret_cast<std::uintptr_t>(&request));
	if (result != qos::limits::OK) {
		errno = qos::posix::resource::detail::error_of(result);
		return -1;
	}
	if (old_limit != nullptr) {
		*old_limit = {request.old_limit.current, request.old_limit.maximum};
	}
	return 0;
}

int getrlimit(const int resource, struct rlimit *limit)
{
	if (limit == nullptr) {
		errno = EFAULT;
		return -1;
	}
	return prlimit(0, resource, nullptr, limit);
}

int setrlimit(const int resource, const struct rlimit *limit)
{
	if (limit == nullptr) {
		errno = EFAULT;
		return -1;
	}
	return prlimit(0, resource, limit, nullptr);
}
