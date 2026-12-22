#include "passphrase.h"

#include "qos/modules/channels.h"
#include "qos/runtime/stream.h"

#include <cstddef>

namespace sudo::passphrase::detail {

constexpr char INTERRUPT = 0x03;	// Ctrl+C
constexpr char END = 0x04;		// Ctrl+D
constexpr char DELETE = 0x7F;		// what Backspace sends

// Typed on the terminal: raw mode without echo, the line edited here
std::optional<std::string> typed()
{
	const auto modes = channels::mode(channels::IN);
	if (!channels::set_mode(channels::IN, channels::MODE_CR_TO_NL | channels::MODE_NL_TO_CRNL)) {
		return std::nullopt;
	}
	std::string line;
	bool is_given = false;
	for (;;) {
		char c{};
		if (channels::read(channels::IN, {&c, 1}) != 1 || c == INTERRUPT || (c == END && line.empty())) {
			break;
		}
		if (c == '\n' || c == '\r') {
			is_given = true;
			break;
		}
		if (c == DELETE || c == '\b') {
			if (!line.empty()) {
				line.back() = '\0';
				line.pop_back();
			}
		} else if (static_cast<unsigned char>(c) >= ' ') {
			line += c;
		}
	}
	static_cast<void>(channels::set_mode(channels::IN, modes));
	qos::runtime::stream::err().write(std::string_view{"\n"});
	if (!is_given) {
		forget(line);
		return std::nullopt;
	}
	return line;
}

// The next line of a file or pipe
std::optional<std::string> read_line(std::string &left_over)
{
	for (;;) {
		if (const auto end = left_over.find('\n'); end != std::string::npos) {
			std::string line = left_over.substr(0, end);
			left_over.erase(0, end + 1);
			while (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			return line;
		}
		char buffer[512];
		const auto got = qos::runtime::stream::in().read(buffer);
		if (got == 0) {
			if (left_over.empty()) {
				return std::nullopt;
			}
			std::string line;
			line.swap(left_over);
			return line;
		}
		left_over.append(buffer, got);
	}
}

} // namespace sudo::passphrase::detail

namespace sudo::passphrase {

bool is_terminal()
{
	return channels::mode(channels::IN) != channels::NO_MODES;
}

std::optional<std::string> ask(const std::string_view prompt, std::string &left_over)
{
	if (is_terminal() && left_over.empty()) {
		qos::runtime::stream::err().write(prompt);	// someone types it: say what
		return detail::typed();
	}
	return detail::read_line(left_over);	// given by a program or a file: nobody to ask
}

void forget(std::string &passphrase)
{
	for (auto &c : passphrase) {
		static_cast<volatile char &>(c) = '\0';
	}
	passphrase.clear();
}

} // namespace sudo::passphrase
