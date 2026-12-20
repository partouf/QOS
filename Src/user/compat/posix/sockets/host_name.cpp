// The host's name (gethostname in <unistd.h>, uname in <sys/utsname.h>):
// the runtime's (qos/runtime/system.h: etc/hostname). Apart from
// names.cpp, so that programs that only call these don't link
// getaddrinfo's DNS (and its modules).
#include <errno.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "files/text_files.h"

#include "qos/runtime/system.h"

int gethostname(char *name, const size_t length)
{
	if (!qos::posix::text_files::copy(qos::runtime::system::names().host, name, length)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	return 0;
}

int uname(struct utsname *name)
{
	namespace text_files = qos::posix::text_files;
	if (name == nullptr) {
		errno = EFAULT;
		return -1;
	}
	const auto names = qos::runtime::system::names();
	*name = {};
	text_files::copy(names.system, name->sysname, sizeof(name->sysname));
	if (!text_files::copy(names.host, name->nodename, sizeof(name->nodename))) {
		text_files::copy("qos", name->nodename, sizeof(name->nodename));
	}
	text_files::copy(names.release, name->release, sizeof(name->release));
	text_files::copy(names.version, name->version, sizeof(name->version));
	text_files::copy(names.machine, name->machine, sizeof(name->machine));
	return 0;
}
