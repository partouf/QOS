// Host test of netterm's telnet layer (Src/modules/netterm/telnet;
// tools/tests/run.sh)
#include "telnet.h"

#include <cstdio>
#include <span>
#include <string>
#include <string_view>

namespace {

namespace telnet = netterm::telnet;

int checks = 0;
int failed = 0;

void check(const bool ok, const char *what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}

std::string bytes(std::initializer_list<int> values)
{
	std::string text;
	for (const auto value : values) {
		text += static_cast<char>(value);
	}
	return text;
}

telnet::Received feed(telnet::Session &session, const std::string_view text)
{
	return session.receive(std::span<const char>{text.data(), text.size()});
}

void test_lines()
{
	telnet::Session session;
	auto received = feed(session, "print(1+2)\r\n");
	check(received.lines == "print(1+2)\n" && received.answer.empty(), "lines: CR LF ends a line");
	received = feed(session, "pri");
	check(received.lines.empty(), "lines: a partial line is kept");
	received = feed(session, "nt(x)\r");
	check(received.lines == "print(x)\n", "lines: completed across segments, ended by its CR");
	received = feed(session, "\nnext\r");
	check(received.lines == "next\n", "lines: the LF after a CR in the next segment belongs to it");
	received = feed(session, std::string{"\0", 1} + "a\nb\n");
	check(received.lines == "a\nb\n", "lines: CR NUL, then bare LFs");
	received = feed(session, std::string(telnet::MAX_LINE + 10, 'x'));
	check(received.lines.size() == telnet::MAX_LINE + 1, "lines: a very long line handed on in pieces");
}

void test_commands()
{
	telnet::Session session;
	auto received = feed(session, "a" + bytes({telnet::IAC, telnet::IAC}) + "b\r\n");
	check(received.lines == "a\xFF" "b\n", "commands: IAC IAC is 0xFF");
	received = feed(session, "ab" + bytes({telnet::IAC}));
	check(received.lines.empty(), "commands: IAC at the end of a segment");
	received = feed(session, bytes({telnet::IP}) + "c\r\n");
	check(received.has_interrupt && received.lines == "abc\n", "commands: IAC IP split across reads, Ctrl-C reported");
	received = feed(session, "x" + bytes({telnet::IAC, 242, telnet::IAC, 241}) + "y\r\n");	// DM, NOP
	check(received.lines == "xy\n" && !received.has_interrupt, "commands: DM and NOP taken out");
	received = feed(session, "abc" + bytes({telnet::IAC, telnet::EC}) + "d" + bytes({telnet::IAC, telnet::EL}) + "ok\r\n");
	check(received.lines == "ok\n", "commands: EC and EL edit the line");
	received = feed(session, "s" + bytes({telnet::IAC, telnet::SB, 24, 0, 'x', telnet::IAC, telnet::IAC, 'y'}));
	check(received.lines.empty(), "commands: inside a subnegotiation");
	received = feed(session, bytes({telnet::IAC, telnet::SE}) + "t\r\n");
	check(received.lines == "st\n", "commands: a subnegotiation split across reads, skipped");
}

void test_negotiation()
{
	telnet::Session session;
	// what Linux's telnet sends first: DO SUPPRESS-GO-AHEAD, WILL TERMINAL-TYPE, ...
	auto received = feed(session, bytes({telnet::IAC, telnet::DO, 3, telnet::IAC, telnet::WILL, 24, telnet::IAC,
		telnet::WILL, 31, telnet::IAC, telnet::DO, 1}));
	check(received.answer == bytes({telnet::IAC, telnet::WONT, 3, telnet::IAC, telnet::DONT, 24, telnet::IAC,
		telnet::DONT, 31, telnet::IAC, telnet::WONT, 1}), "negotiation: DO answered WONT, WILL answered DONT");
	received = feed(session, bytes({telnet::IAC, telnet::WONT, 24, telnet::IAC, telnet::DONT, 1}));
	check(received.answer.empty(), "negotiation: WONT and DONT never answered (no loops)");
	received = feed(session, bytes({telnet::IAC}));
	received = feed(session, bytes({telnet::WILL}));
	received = feed(session, bytes({32}) + "hi\r\n");
	check(received.answer == bytes({telnet::IAC, telnet::DONT, 32}) && received.lines == "hi\n",
		"negotiation: split into single bytes");
}

void test_encode()
{
	check(telnet::encode("3\n> ") == "3\r\n> ", "encode: \\n as \\r\\n");
	check(telnet::encode("a\rb") == std::string{"a\r\0b", 4}, "encode: a bare \\r as \\r\\0");
	check(telnet::encode("a\r\nb") == "a\r\nb", "encode: \\r\\n stays");
	check(telnet::encode("\xFF") == "\xFF\xFF", "encode: 0xFF doubled");
	check(telnet::encode("") == "", "encode: nothing");
}

} // namespace

int main()
{
	test_lines();
	test_commands();
	test_negotiation();
	test_encode();
	std::printf("telnet: %d checks, %d failed\n", checks, failed);
	return failed;
}
