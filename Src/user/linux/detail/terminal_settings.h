// A terminal's settings as a Linux program asks for them (ioctl TCGETS,
// TCSETS, TIOCGWINSZ): Linux's struct termios to and from QOS's
// (terminal_settings.cpp)
#pragma once

#include <termios.h>

#include <cstdint>

namespace linux_layer::files::detail {

// Linux's struct termios, as ioctl(TCGETS) fills it
struct Terminal {
	std::uint32_t input, output, control, local;
	std::uint8_t line;
	std::uint8_t characters[19];
};
constexpr std::uint32_t TCGETS = 0x5401;
constexpr std::uint32_t TCSETS = 0x5402;	// and TCSETSW
constexpr std::uint32_t TCSETSF = 0x5404;
constexpr std::uint32_t TIOCGWINSZ_OF_LINUX = 0x5413;
// Its bits that QOS's terminals have too
constexpr std::uint32_t SIGNALS = 0x1;		// local: ISIG
constexpr std::uint32_t LINE_AT_A_TIME = 0x2;	// ICANON
constexpr std::uint32_t WITH_ECHO = 0x8;	// ECHO
constexpr std::uint32_t RETURN_IS_NEWLINE = 0x100;	// input: ICRNL
constexpr std::uint32_t PROCESSED_OUTPUT = 0x1;	// output: OPOST
constexpr std::uint32_t NEWLINE_RETURNS = 0x4;	// output: ONLCR
constexpr std::uint32_t MOST_TIME = 5;		// characters: VTIME, VMIN
constexpr std::uint32_t LEAST_COUNT = 6;
// The control characters' places in Linux's c_cc (QOS's C library has others)
constexpr std::uint32_t INTERRUPT = 0, QUIT = 1, ERASE = 2, KILL_LINE = 3, END_OF_FILE = 4, START = 8, STOP = 9,
	SUSPEND = 10, REPRINT = 12, WORD_ERASE = 14, LITERAL_NEXT = 15;

void put_characters(Terminal &terminal, const termios &own);
Terminal terminal_of(const int descriptor);
std::int32_t set_terminal(const int descriptor, const Terminal &wanted);

} // namespace linux_layer::files::detail
