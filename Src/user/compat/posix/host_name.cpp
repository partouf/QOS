// The host's name (gethostname in <unistd.h>, uname in <sys/utsname.h>):
// etc/hostname. Apart from names.cpp, so that programs that only call
// these don't link getaddrinfo's DNS (and its modules).
#include <errno.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "hosts_file.h"
#include "text_files.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace qos::posix::host_name::detail {

constexpr const char *HOSTNAME_PATH = "etc/hostname";
constexpr std::string_view DEFAULT_HOSTNAME = "qos";
constexpr std::size_t MAX_NAME = 255;

std::string hostname()
{
	const auto text = text_files::whole(HOSTNAME_PATH);
	std::string_view rest = text;
	auto name = hosts_file::next_line(rest);
	while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) {
		name.remove_prefix(1);
	}
	while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) {
		name.remove_suffix(1);
	}
	return std::string{name.empty() || name.size() > MAX_NAME ? DEFAULT_HOSTNAME : name};
}

} // namespace qos::posix::host_name::detail

int gethostname(char *name, const size_t length)
{
	namespace detail = qos::posix::host_name::detail;
	if (!qos::posix::text_files::copy(detail::hostname(), name, length)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	return 0;
}

// QOS has no version number yet: release "0"; the node is the host name
// (etc/hostname)
int uname(struct utsname *name)
{
	namespace detail = qos::posix::host_name::detail;
	namespace text_files = qos::posix::text_files;
	if (name == nullptr) {
		errno = EFAULT;
		return -1;
	}
	*name = {};
	text_files::copy("QOS", name->sysname, sizeof(name->sysname));
	if (!text_files::copy(detail::hostname(), name->nodename, sizeof(name->nodename))) {
		text_files::copy("qos", name->nodename, sizeof(name->nodename));
	}
	text_files::copy("0", name->release, sizeof(name->release));
	text_files::copy("QOS", name->version, sizeof(name->version));
	text_files::copy("i686", name->machine, sizeof(name->machine));
	return 0;
}
