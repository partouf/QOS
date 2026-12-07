// The terminal calls (<termios.h>, <sys/ioctl.h>) on the standard
// streams: the console is 80 by 25, reads a line at a time and shows what
// is typed (ICANON, ECHO). Those settings can't be changed yet, so
// tcsetattr takes only what tcgetattr says; anything else is refused
// (EINVAL), and a program that wanted to hide input (a password) learns
// that it couldn't. Other descriptors aren't terminals (ENOTTY).
#include <errno.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include "descriptors.h"

#include <cstring>

namespace qos::posix::terminal::detail {

constexpr unsigned short ROWS = 25;
constexpr unsigned short COLUMNS = 80;

// 0 if fd is a terminal, else -1 with errno EBADF or ENOTTY
int check_terminal(const int fd)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	return operations->is_terminal ? 0 : descriptors::failed(ENOTTY);
}

termios console_settings()
{
	termios settings{};
	settings.c_lflag = ICANON | ECHO;
	return settings;
}

winsize console_size()
{
	winsize size{};
	size.ws_row = ROWS;
	size.ws_col = COLUMNS;
	return size;
}

} // namespace qos::posix::terminal::detail

int tcgetattr(const int fd, struct termios *settings)
{
	namespace detail = qos::posix::terminal::detail;
	if (detail::check_terminal(fd) != 0) {
		return -1;
	}
	if (settings == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	*settings = detail::console_settings();
	return 0;
}

int tcsetattr(const int fd, int, const struct termios *settings)
{
	namespace detail = qos::posix::terminal::detail;
	if (detail::check_terminal(fd) != 0) {
		return -1;
	}
	if (settings == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	const auto current = detail::console_settings();
	return std::memcmp(settings, &current, sizeof(current)) == 0 ? 0 : qos::posix::descriptors::failed(EINVAL);
}

int tcgetwinsize(const int fd, struct winsize *size)
{
	namespace detail = qos::posix::terminal::detail;
	if (detail::check_terminal(fd) != 0) {
		return -1;
	}
	if (size == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	*size = detail::console_size();
	return 0;
}

// TIOCGWINSZ only (the console's size)
int ioctl(const int fd, const unsigned long op, void *param)
{
	namespace descriptors = qos::posix::descriptors;
	if (descriptors::operations_of(fd) == nullptr) {
		return descriptors::failed(EBADF);
	}
	if (op == TIOCGWINSZ) {
		return tcgetwinsize(fd, static_cast<struct winsize *>(param));
	}
	return descriptors::failed(ENOTTY);
}
