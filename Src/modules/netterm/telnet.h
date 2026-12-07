#pragma once

// The server side of the telnet protocol (RFC 854), generic and pure
// (standard headers only, tested on the host): it turns what a client
// sends into whole lines for a terminal, and text for the client into
// what telnet sends.
//
// - Every option is refused: a WILL is answered DONT and a DO is answered
//   WONT, a WONT or DONT never (so nothing loops, RFC 1143). A standard
//   client then stays in its default mode: it sends a line at a time and
//   echoes locally.
// - The state carries over between calls: an IAC, a CR, an option or a
//   subnegotiation (SB ... IAC SE) may be split across segments.
// - IAC IAC is the byte 0xFF; IAC IP (Ctrl-C) is reported; IAC EC and IAC
//   EL erase in the line being collected; IAC DM, NOP, GA and the other
//   two-byte commands are taken out.
// - Input is collected up to a whole line ("\r\n", "\r\0" or a bare '\n'
//   end it, as '\n'), since a terminal takes whole lines; a line longer
//   than MAX_LINE is handed on in pieces.
// - Output: '\n' goes as "\r\n", a bare '\r' as "\r\0", 0xFF as IAC IAC.
//
//   netterm::telnet::Session session;
//   const auto received = session.receive(bytes);	// std::span<const char>
//   ... send received.answer, type received.lines ...
//   send(netterm::telnet::encode(text));

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace netterm::telnet {

constexpr std::uint8_t IAC = 255;
constexpr std::uint8_t DONT = 254;
constexpr std::uint8_t DO = 253;
constexpr std::uint8_t WONT = 252;
constexpr std::uint8_t WILL = 251;
constexpr std::uint8_t SB = 250;
constexpr std::uint8_t EL = 248;	// erase line
constexpr std::uint8_t EC = 247;	// erase character
constexpr std::uint8_t IP = 244;	// interrupt process
constexpr std::uint8_t SE = 240;

constexpr std::size_t MAX_LINE = 4096;

struct Received {
	std::string lines;		// whole lines, each ending with '\n'
	std::string answer;		// to send back (option refusals)
	bool has_interrupt = false;	// IAC IP came
};

class Session {
public:
	[[nodiscard]] Received receive(std::span<const char> bytes);

private:
	enum class State : std::uint8_t {
		DATA,
		CARRIAGE_RETURN,	// after a CR: LF or NUL belong to it
		COMMAND,		// after IAC
		OPTION,			// after IAC and a verb: the option
		SUBNEGOTIATION,		// after IAC SB, until IAC SE
		SUBNEGOTIATION_COMMAND,	// an IAC in a subnegotiation
	};

	void take(char byte, Received &received);
	void end_line(Received &received);

	State state_ = State::DATA;
	std::uint8_t verb_ = 0;
	std::string line_;	// collected, not ended yet
};

// Text for the client, as telnet sends it
[[nodiscard]] std::string encode(std::string_view text);

} // namespace netterm::telnet
