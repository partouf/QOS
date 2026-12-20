// fork: a copy of the program (qos::runtime::copy); waiting for it:
// children.cpp. A file of its own: only programs that fork link it.
//
// What a copy shares with its original is what QKernel and the modules
// keep: the standard streams with their positions, the environment and
// working directory (QOS's environment group), and /tmp. Descriptors come
// along in its memory, but each has its own position from then on; sockets
// don't work in it. Pipes are shared with it (pipes.h, prepare_for_copy):
// fork fails with EAGAIN if fs has no room for that. In a program with
// threads only the calling thread goes on in the copy (as POSIX says),
// pthread_atfork's handlers around it (libpthread's). At most RLIMIT_NPROC
// programs of one family (EAGAIN).
#include <errno.h>
#include <sched.h>
#include <unistd.h>

#include "process/children.h"
#include "console.h"
#include "files/pipes.h"
#include "qos/runtime/programs.h"

#include <cstdint>

namespace qos::posix::fork::detail {

int error_of(const run::Result result)
{
	switch (result) {
	case run::Result::OVER_LIMIT:
	case run::Result::NO_CORE:
	case run::Result::LIST_FULL: return EAGAIN;
	case run::Result::NO_MEMORY: return ENOMEM;
	default: return ENOTSUP;
	}
}

} // namespace qos::posix::fork::detail

// libpthread's (pthread.cpp: pthread_atfork, its table of threads); not
// there in a program without it
extern "C" [[gnu::weak]] void qos_pthread_before_fork();
extern "C" [[gnu::weak]] void qos_pthread_after_fork(int is_copy);

pid_t fork()
{
	namespace detail = qos::posix::fork::detail;
	qos::posix::console::flush();
	if (!qos::posix::pipes::prepare_for_copy()) {
		errno = EAGAIN;
		return -1;
	}
	if (qos_pthread_before_fork != nullptr) {
		qos_pthread_before_fork();
	}
	const auto copy = qos::runtime::copy(qos::run::Sharing::ALLOWED);
	if (qos_pthread_after_fork != nullptr) {
		qos_pthread_after_fork(copy && *copy == 0 ? 1 : 0);
	}
	if (!copy) {
		errno = detail::error_of(copy.error());
		return -1;
	}
	if (*copy == 0) {
		qos::posix::children::forget();	// the original's
	} else {
		qos::posix::children::add(*copy);
	}
	return static_cast<pid_t>(*copy);
}
