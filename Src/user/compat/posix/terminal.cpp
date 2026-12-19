// The terminal calls (<termios.h>, <sys/ioctl.h>) on the standard
// streams: the console is 80 by 25. ICANON (whole lines), ECHO and ICRNL
// (Enter as '\n') are the terminal's modes in the module channels
// (channels::set_mode: off, every key is bytes at once, as an xterm sends
// them); VMIN and VTIME are kept here, for read on the standard input
// (files.cpp). Other flags are taken and ignored, as ports expect. Other
// descriptors aren't terminals (ENOTTY).
#include <errno.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include "descriptors.h"
#include "terminal.h"
#include "qos/modules/channels.h"

#include <cstdint>
#include <cstring>

namespace qos::posix::terminal::detail {

constexpr unsigned short ROWS = 25;
constexpr unsigned short COLUMNS = 80;

// VMIN and VTIME as tcsetattr left them (raw reads: at least 1 byte, no time)
constinit unsigned char minimum = 1;
constinit unsigned char tenths = 0;

// 0 if fd is a terminal, else -1 with errno EBADF or ENOTTY
int check_terminal(const int fd)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	const bool is_one = operations->is_terminal != nullptr && operations->is_terminal(descriptors::open_file_of(fd));
	return is_one ? 0 : descriptors::failed(ENOTTY);
}

// The standard input's modes: channels', or the defaults if it reads no
// terminal (a file)
std::uint32_t input_modes()
{
	const auto modes = channels::mode(channels::IN);
	return modes == channels::NO_MODES ? channels::DEFAULT_MODES : modes;
}

termios console_settings()
{
	const auto modes = input_modes();
	termios settings{};
	settings.c_lflag = ((modes & channels::MODE_CANONICAL) != 0 ? ICANON : 0) | ((modes & channels::MODE_ECHO) != 0 ? ECHO : 0);
	settings.c_iflag = (modes & channels::MODE_CR_TO_NL) != 0 ? ICRNL : 0;
	settings.c_oflag = (modes & channels::MODE_NL_TO_CRNL) != 0 ? OPOST | ONLCR : 0;
	// the control characters a terminal starts with: Backspace's DEL (what
	// channels sends for it) is the erase character, editors take it from here
	settings.c_cc[VERASE] = 0x7F;
	settings.c_cc[VINTR] = 0x03;	// ^C
	settings.c_cc[VQUIT] = 0x1C;	// ^\ (backslash)
	settings.c_cc[VKILL] = 0x15;	// ^U
	settings.c_cc[VEOF] = 0x04;	// ^D
	settings.c_cc[VSTART] = 0x11;	// ^Q
	settings.c_cc[VSTOP] = 0x13;	// ^S
	settings.c_cc[VSUSP] = 0x1A;	// ^Z
	settings.c_cc[VMIN] = minimum;
	settings.c_cc[VTIME] = tenths;
	return settings;
}

// The terminal's size now; 80 by 25 if none of the standard streams leads
// to one
winsize console_size()
{
	channels::Size size{COLUMNS, ROWS};
	for (const auto channel : {channels::OUT, channels::IN, channels::ERR}) {
		if (channels::size(channel, size)) {
			break;
		}
	}
	winsize result{};
	result.ws_row = static_cast<unsigned short>(size.rows);
	result.ws_col = static_cast<unsigned short>(size.columns);
	return result;
}

} // namespace qos::posix::terminal::detail

namespace qos::posix::terminal {

InputTiming input_timing()
{
	return InputTiming{(detail::input_modes() & channels::MODE_CANONICAL) != 0, detail::minimum, detail::tenths};
}

} // namespace qos::posix::terminal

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
	const bool newline_returns = (settings->c_oflag & OPOST) != 0 && (settings->c_oflag & ONLCR) != 0;
	const std::uint32_t modes = ((settings->c_lflag & ICANON) != 0 ? channels::MODE_CANONICAL : 0)
		| ((settings->c_lflag & ECHO) != 0 ? channels::MODE_ECHO : 0) | ((settings->c_iflag & ICRNL) != 0 ? channels::MODE_CR_TO_NL : 0)
		| (newline_returns ? channels::MODE_NL_TO_CRNL : 0);
	static_cast<void>(channels::set_mode(channels::IN, modes));	// false: input isn't a terminal (a file): nothing to set
	detail::minimum = settings->c_cc[VMIN];
	detail::tenths = settings->c_cc[VTIME];
	return 0;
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

// The standard streams are the program's terminal (a channel of the module
// channels): its name is /dev/tty
int ttyname_r(const int fd, char *name, const size_t size)
{
	if (!isatty(fd)) {
		return errno;
	}
	constexpr char TERMINAL[] = "/dev/tty";
	if (size < sizeof(TERMINAL)) {
		return ERANGE;
	}
	memcpy(name, TERMINAL, sizeof(TERMINAL));
	return 0;
}

// No pseudo-terminals
extern "C" char *ptsname(int)
{
	errno = ENOTTY;
	return nullptr;
}

// Raw settings, as BSD and glibc make them (tcsetattr says whether the
// terminal takes them)
extern "C" void cfmakeraw(struct termios *settings)
{
	settings->c_iflag &= ~static_cast<tcflag_t>(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
	settings->c_oflag &= ~static_cast<tcflag_t>(OPOST);
	settings->c_lflag &= ~static_cast<tcflag_t>(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
	settings->c_cflag &= ~static_cast<tcflag_t>(CSIZE | PARENB);
	settings->c_cflag |= CS8;
	settings->c_cc[VMIN] = 1;
	settings->c_cc[VTIME] = 0;
}

// The terminal's output is written when write returns: nothing to wait for
int tcdrain(const int fd)
{
	return isatty(fd) ? 0 : -1;
}
