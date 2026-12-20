// A terminal's settings for a Linux program (see terminal_settings.h)
#include "detail/terminal_settings.h"

#include "files.h"
#include "directories.h"
#include "framebuffer.h"
#include "../compat/posix/shared_memory.h"
#include "process.h"
#include "raw_keys.h"
#include "sockets.h"
#include "sound.h"
#include "translation.h"

#include "qos/modules/display.h"
#include "qos/modules/fs.h"
#include "qos/runtime/pages.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

namespace linux_layer::files::detail {

// Linux's c_cc from QOS's (the erase character above all: Backspace's DEL,
// which vim takes from here); those QOS's C library hasn't, as Linux starts
void put_characters(Terminal &terminal, const termios &own)
{
	terminal.characters[INTERRUPT] = own.c_cc[VINTR];
	terminal.characters[QUIT] = own.c_cc[VQUIT];
	terminal.characters[ERASE] = own.c_cc[VERASE];
	terminal.characters[KILL_LINE] = own.c_cc[VKILL];
	terminal.characters[END_OF_FILE] = own.c_cc[VEOF];
	terminal.characters[START] = own.c_cc[VSTART];
	terminal.characters[STOP] = own.c_cc[VSTOP];
	terminal.characters[SUSPEND] = own.c_cc[VSUSP];
	terminal.characters[REPRINT] = 0x12;	// ^R
	terminal.characters[WORD_ERASE] = 0x17;	// ^W
	terminal.characters[LITERAL_NEXT] = 0x16;	// ^V
}

Terminal terminal_of(const int descriptor)
{
	Terminal terminal{};
	termios own{};
	if (tcgetattr(descriptor, &own) != 0) {
		terminal.local = SIGNALS | LINE_AT_A_TIME | WITH_ECHO;	// an output: as a terminal starts
		terminal.output = PROCESSED_OUTPUT | NEWLINE_RETURNS;
		return terminal;
	}
	terminal.input = (own.c_iflag & ICRNL) != 0 ? RETURN_IS_NEWLINE : 0;
	terminal.output = ((own.c_oflag & OPOST) != 0 ? PROCESSED_OUTPUT : 0) | ((own.c_oflag & ONLCR) != 0 ? NEWLINE_RETURNS : 0);
	terminal.local = SIGNALS | ((own.c_lflag & ICANON) != 0 ? LINE_AT_A_TIME : 0) | ((own.c_lflag & ECHO) != 0 ? WITH_ECHO : 0);
	put_characters(terminal, own);
	terminal.characters[MOST_TIME] = own.c_cc[VTIME];
	terminal.characters[LEAST_COUNT] = own.c_cc[VMIN];
	return terminal;
}

std::int32_t set_terminal(const int descriptor, const Terminal &wanted)
{
	termios own{};
	if (tcgetattr(descriptor, &own) != 0) {
		return -translation::linux_error(errno);
	}
	const auto set = [](tcflag_t &flags, const tcflag_t flag, const bool is_on) { flags = is_on ? flags | flag : flags & ~flag; };
	set(own.c_iflag, ICRNL, (wanted.input & RETURN_IS_NEWLINE) != 0);
	set(own.c_oflag, OPOST, (wanted.output & PROCESSED_OUTPUT) != 0);
	set(own.c_oflag, ONLCR, (wanted.output & NEWLINE_RETURNS) != 0);
	set(own.c_lflag, ICANON, (wanted.local & LINE_AT_A_TIME) != 0);
	set(own.c_lflag, ECHO, (wanted.local & WITH_ECHO) != 0);
	own.c_cc[VTIME] = wanted.characters[MOST_TIME];
	own.c_cc[VMIN] = wanted.characters[LEAST_COUNT];
	return translation::result_of(tcsetattr(descriptor, TCSANOW, &own));
}


} // namespace linux_layer::files::detail
