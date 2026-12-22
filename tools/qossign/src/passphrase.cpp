// Asking for the release key's passphrase (see passphrase.h)
#include "passphrase.h"

#include "../../../third_party/monocypher/src/monocypher.h"

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

#include <iostream>

namespace qossign::passphrase::detail {

// A line from file, up to its newline
std::optional<std::string> line_from(const int file)
{
	std::string line;
	for (;;) {
		char c{};
		const auto got = ::read(file, &c, 1);
		if (got <= 0) {
			if (line.empty()) {
				return std::nullopt;
			}
			break;
		}
		if (c == '\n') {
			break;
		}
		line += c;
	}
	while (!line.empty() && line.back() == '\r') {
		line.pop_back();
	}
	return line;
}

} // namespace qossign::passphrase::detail

namespace qossign::passphrase {

std::optional<std::string> ask(const std::string &prompt)
{
	const int terminal = ::open("/dev/tty", O_RDWR | O_CLOEXEC | O_NOCTTY);
	if (terminal < 0) {
		return detail::line_from(STDIN_FILENO);
	}
	static_cast<void>(::write(terminal, prompt.data(), prompt.size()));
	termios before{};
	const bool has_modes = ::tcgetattr(terminal, &before) == 0;
	if (has_modes) {
		termios quiet = before;
		quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
		quiet.c_lflag |= ECHONL;
		static_cast<void>(::tcsetattr(terminal, TCSAFLUSH, &quiet));
	}
	auto line = detail::line_from(terminal);
	if (has_modes) {
		static_cast<void>(::tcsetattr(terminal, TCSAFLUSH, &before));
	}
	::close(terminal);
	return line;
}

void forget(std::string &passphrase)
{
	crypto_wipe(passphrase.data(), passphrase.size());
	passphrase.clear();
}

} // namespace qossign::passphrase
