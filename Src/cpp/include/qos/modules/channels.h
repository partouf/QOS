#pragma once

// The interface of the ring 0 module channels (Src/modules/channels/):
// where a program's standard streams lead. Plain C++: it needs nothing from
// QOS.
//
// Every program has three channels: IN (0), OUT (1) and ERR (2). A program
// writes and reads its own (programs use qos::runtime::stream::out(), err() and
// in(), qos/runtime/stream.h, which call write() and read()). Where a channel leads
// is decided by whoever starts the program, before it runs
// (connect_console, attach_terminal, connect_file; modules and QKernel
// only): by default OUT and ERR go to terminal 0 and IN gives nothing.
// What goes to the screen also goes to the serial port, as all screen
// output does (in QEMU ./run.sh writes it to serial.log); what goes to a
// file doesn't. A
// file must exist; writing goes through the module fs, so it can only grow
// up to the end of its sectors.
//
// The module forgets a program's connections when it ends
// (programs::ENDED).

#include <cstdint>
#include <span>
#include <string_view>

namespace channels {

// A program's channel (its standard streams)
enum class Channel : std::uint32_t {
	IN = 0,
	OUT = 1,
	ERR = 2,
};
constexpr Channel IN = Channel::IN;
constexpr Channel OUT = Channel::OUT;
constexpr Channel ERR = Channel::ERR;
constexpr std::uint32_t COUNT = 3;	// the channels, 0 .. COUNT - 1

// channels::write(channel, data) -> how many bytes of data the calling
// program's channel took: all of it, fewer if a file is full, 0 for IN or
// an unknown channel. To a stream of fs (fs::STREAMS) it waits until all of
// it went in; BROKEN once nobody reads that any more (the runtime then ends
// the program as SIGPIPE does).
constexpr std::uint32_t BROKEN = 0xFFFFFFFE;
std::uint32_t write(Channel channel, std::span<const char> data);

// channels::read(channel, data) -> how many bytes were read into data from
// the calling program's channel: 0 at the end (and always from the screen).
// From a terminal or a stream of fs it waits until there is something.
std::uint32_t read(Channel channel, std::span<char> data);

// A terminal's modes (termios' ICANON, ECHO, ICRNL; and for its output
// OPOST with ONLCR), per terminal, all on by default and again when the
// program that reads it ends.
// MODE_CANONICAL: read() gives whole lines, typed with echo and Backspace;
// without it (raw mode) every key is bytes at once, as an xterm sends them
// (Docs/Ncurses.md, "The key sequences": arrows ESC [ A, F1 ESC O P,
// Ctrl+C 0x03, ...), and read() gives what is there, at least one byte.
// MODE_ECHO: in raw mode, printable bytes are echoed too. MODE_CR_TO_NL: Enter's '\r'
// arrives as '\n'. MODE_NL_TO_CRNL: a '\n' the program writes starts the
// line too (without it, as in a full-screen program's raw output, only the
// next row, the column kept).
constexpr std::uint32_t MODE_CANONICAL = 1u << 0;
constexpr std::uint32_t MODE_ECHO = 1u << 1;
constexpr std::uint32_t MODE_CR_TO_NL = 1u << 2;
constexpr std::uint32_t MODE_NL_TO_CRNL = 1u << 3;
constexpr std::uint32_t DEFAULT_MODES = MODE_CANONICAL | MODE_ECHO | MODE_CR_TO_NL | MODE_NL_TO_CRNL;
constexpr std::uint32_t NO_MODES = 0xFFFFFFFF;	// mode(), available(): not a terminal

// channels::set_mode(channel, modes) -> whether the terminal the calling
// program's channel (IN) reads from now has those modes (false if it reads
// no terminal); leaving MODE_CANONICAL hands what is typed so far to read().
// channels::mode(channel) -> its modes, NO_MODES if not a terminal.
[[nodiscard]] bool set_mode(Channel channel, std::uint32_t modes);
std::uint32_t mode(Channel channel);

// channels::is_num_lock_on(channel) -> whether Num Lock is on in the terminal
// the channel reads from (each has its own, on at the start; the key switches
// that of the terminal shown). False if it reads none, or a remote one: its
// client's keyboard decides.
[[nodiscard]] bool is_num_lock_on(Channel channel);

// channels::available(channel) -> the bytes read() would give now without
// waiting (MODE_CANONICAL: of whole lines), NO_MODES if the channel isn't a
// terminal (a file: always ready; so says a stream, though read() may wait).
// For poll() on the standard input.
std::uint32_t available(Channel channel);

// channels::read_within(channel, data, milliseconds) -> as read(), but a
// terminal waits at most milliseconds for something (0: not at all) and
// gives 0 if nothing came (termios' VMIN 0, VTIME).
std::uint32_t read_within(Channel channel, std::span<char> data, std::uint32_t milliseconds);

// channels::connect_console(program, channel) -> whether that program's
// channel now leads to the screen (the default for OUT and ERR). Modules
// only.
[[nodiscard]] bool connect_console(std::uint32_t program, Channel channel);

// channels::connect_file(program, channel, path, append) -> whether that
// program's channel now leads to the file at path: OUT and ERR write from
// its end (append) or from its start, over what is there (the size doesn't
// shrink); IN reads from its start (append doesn't
// apply). Or to a stream of the caller's family (fs::STREAMS): IN reads it,
// OUT and ERR write to it. Or to NULL_DEVICE, in every program's place (its
// own mounts don't matter): IN is at its end, what OUT and ERR write goes
// nowhere. False if the file doesn't exist, the path is longer than
// 64 characters, or the table is full. Modules only.
constexpr std::string_view NULL_DEVICE = "dev/null";
[[nodiscard]] bool connect_file(std::uint32_t program, Channel channel, std::string_view path, bool append);

// The terminals: TERMINALS texts (the last MAX_LINES lines each, as
// written), one of them shown on the screen (Alt+F1 .. Alt+F8). Terminal 0
// gets QKernel's own output and the programs' by default; attach_terminal
// sends a program's channel to another one.
constexpr std::uint32_t TERMINALS = 8;

// A terminal, by its number 0 .. TERMINALS - 1 (static_cast<channels::Terminal>(n))
enum class Terminal : std::uint32_t {
	NONE = 0xFFFFFFFF,	// terminal_of: a file, or no such channel
};
constexpr Terminal NOT_A_TERMINAL = Terminal::NONE;

// channels::terminal_of(channel) -> the terminal the calling program's
// channel leads to (0 by default; a program that reads the keyboard itself
// subscribes with it as the key, qos/modules/keyboard.h), NOT_A_TERMINAL
// for a file or a channel that doesn't exist
Terminal terminal_of(Channel channel);
// channels::input_of(program) -> the terminal that program's IN leads to,
// or NOT_A_TERMINAL: which one it really is on, for sbin/sudod, which starts a
// login's shell there. For clearances 0 to 2.
Terminal input_of(std::uint32_t program);

// channels::size(channel, out) -> whether the calling program's channel
// leads to a terminal; then a Size in out (exactly sizeof(Size) bytes): what
// fits on the screen now (80 by 25 as VGA text, more in a picture). Call the
// overload below.
struct Size {
	std::uint32_t columns;
	std::uint32_t rows;
};
[[nodiscard]] bool size(Channel channel, std::span<char> out);

[[nodiscard]] inline bool size(const Channel channel, Size &size)
{
	return channels::size(channel, std::span<char>{reinterpret_cast<char *>(&size), sizeof(size)});
}

// channels::attach_terminal(program, channel, terminal) -> whether that
// program's channel now leads to the terminal: OUT and ERR are written
// there (terminal 0 also to the serial port), IN reads what is typed while
// the terminal is shown, a line at a time (echoed; Backspace corrects,
// Enter ends it), waiting for one. Modules only.
[[nodiscard]] bool attach_terminal(std::uint32_t program, Channel channel, Terminal terminal);

// channels::inherit(program, from) -> program's channels lead where those
// of the program from do: the same terminal, or the same file at one
// position the two share (what one writes, the other writes after); a
// channel from has no connection for keeps the default. Before program
// runs; then connect_file may still lead a channel elsewhere. False if the
// table is full (program then has none of them). Modules (QKernel) only.
[[nodiscard]] bool inherit(std::uint32_t program, std::uint32_t from);

// channels::show(terminal) -> whether the screen now shows that terminal
// (false before take_screen). QKernel's keyboard driver calls it for
// Alt+F1 .. Alt+F8. Modules, and programs of clearances 0 to 2 (probed's
// qos.show).
[[nodiscard]] bool show(Terminal terminal);

// A picture on the machine's screen that the terminals are drawn in instead
// of VGA text, given by the module that drives the card. Pixels are 32
// bits, 0x00RRGGBB, (0, 0) at the top left.
struct Picture {
	std::uintptr_t pixels;	// where the processor writes them (memory::map_combining)
	std::uint32_t width;
	std::uint32_t height;
	std::uint32_t pitch;	// bytes from one row to the next
	std::uintptr_t hidden;	// a second one of the same size and pitch, not on the screen; 0: there is none, nor the two functions below
	void (*flip)();		// the hidden one is shown from the card's next frame on, and the other is the hidden one; doesn't wait, takes no lock
	bool (*is_flipping)();	// that frame hasn't begun, so what is now the hidden one is still on the screen; takes no lock
	void (*leave)();	// brings the VGA text back on the screen, called when QKernel halts: from anywhere, without a lock
};

// channels::use_picture(picture) -> whether the terminals are drawn in it
// from now on (exactly sizeof(Picture) bytes), with as many columns and
// rows as fit. channels::use_text(): VGA text again, 80 by 25; the module
// then shows that. Modules only. Call the overload below.
[[nodiscard]] bool use_picture(std::span<const char> picture);
void use_text();

[[nodiscard]] inline bool use_picture(const Picture &picture)
{
	return channels::use_picture(std::span<const char>{reinterpret_cast<const char *>(&picture), sizeof(picture)});
}

// channels::picture_size(out) -> whether the terminals are in a picture;
// then a PictureSize in out (exactly sizeof(PictureSize) bytes), in pixels
struct PictureSize {
	std::uint32_t width;
	std::uint32_t height;
};
[[nodiscard]] bool picture_size(std::span<char> out);

// Pixels instead of a terminal's text (the module display):
// channels::cover(terminal, is_covered): its text isn't drawn any more, or
// again. channels::draw_rows(terminal, row, rows, pixels, pitch) -> whether
// that terminal is covered and on the screen; then those rows of pixels, as
// wide as the picture, are drawn from pixels on, pitch bytes apart. Modules
// only.
void cover(Terminal terminal, bool is_covered);
[[nodiscard]] bool draw_rows(Terminal terminal, std::uint32_t row, std::uint32_t rows, std::uintptr_t pixels, std::uint32_t pitch);

// Whole pictures, never half of one and half of the next on the screen:
// channels::draw_hidden(...): draw_rows, into the hidden picture; false
// also if there is none (has_hidden). channels::flip(terminal) -> whether
// that one is shown now, from the card's next frame on (the same
// conditions). channels::is_flipping(): that frame hasn't begun: don't draw
// in the hidden one yet. Modules only.
[[nodiscard]] bool has_hidden();
[[nodiscard]] bool draw_hidden(Terminal terminal, std::uint32_t row, std::uint32_t rows, std::uintptr_t pixels,
	std::uint32_t pitch);
[[nodiscard]] bool flip(Terminal terminal);
[[nodiscard]] bool is_flipping();

// channels::leave_picture(): the VGA text screen, if a picture is shown, for
// the last line of a QKernel that halts. QKernel only.
void leave_picture();

// For a terminal that is used from elsewhere (netterm: over the network):
// channels::watch(terminal) -> whether from now on a copy of what is
// written to it is kept (the newest 16KB); channels::take_output(terminal,
// out) -> how much of that copy was moved into out (0: nothing new);
// channels::inject(terminal, text) -> whether text was added to what is
// typed into it, as whole lines (a missing last '\n' is added; '\r'
// dropped; nothing is echoed), or in raw mode as the bytes they are ("\r\n"
// and "\r\0" from a client as '\r', then MODE_CR_TO_NL): a program reading the
// terminal gets them.
// Modules only.
[[nodiscard]] bool watch(Terminal terminal);
std::uint32_t take_output(Terminal terminal, std::span<char> out);
[[nodiscard]] bool inject(Terminal terminal, std::span<const char> text);

// Remote terminals (pseudo-terminals): a program makes one and is its far
// side, as sbin/sshd for a client's window. It starts programs whose streams
// lead there (RUN with its number, which only its maker and the daemons may), takes what
// they write and types into it. They are terminals as the others are, but
// never on the screen. Open to programs; each only for its maker.
// channels::open_remote(columns, rows) -> a new one, NOT_A_TERMINAL if all
// are in use. channels::resize_remote(terminal, columns, rows): its window
// has another size now. channels::type_remote(terminal, bytes) -> how many
// of these bytes, as an xterm sends them, it took (the others later: nobody
// reads them now). channels::take_remote(terminal, out) -> how much of what
// was written there was moved into out, for an xterm (a line ends with
// "\r\n", and the characters above 0x7F, code page
// 437 as on the screen, are UTF-8); who writes waits when 16KB do. channels::close_remote(terminal),
// or the maker's end: programs reading there get the end, those writing
// BROKEN.
constexpr std::uint32_t REMOTE_TERMINALS = 8;
Terminal open_remote(std::uint32_t columns, std::uint32_t rows);
bool resize_remote(Terminal terminal, std::uint32_t columns, std::uint32_t rows);
std::uint32_t type_remote(Terminal terminal, std::span<const char> bytes);
std::uint32_t take_remote(Terminal terminal, std::span<char> out);
bool close_remote(Terminal terminal);
// channels::owns_remote(program, terminal) -> whether program made it, and
// it isn't closed. For clearances 0 to 2 (QKernel's RUN, sbin/sudod).
[[nodiscard]] bool owns_remote(std::uint32_t program, Terminal terminal);
// For a wait over several modules (netsockets::wait, Kind::REMOTE_TERMINAL),
// modules only. channels::remote_ready(terminal) -> sockets::READABLE:
// output to take, WRITABLE: type_remote takes something; both if it isn't
// the calling program's. channels::watch_remote(terminal) -> the calling flow
// (after threads::prepare_wake) is woken when that changes; false: not the
// caller's. channels::unwatch_remote() takes all of the flow's back.
[[nodiscard]] std::uint32_t remote_ready(Terminal terminal);
[[nodiscard]] bool watch_remote(Terminal terminal);
void unwatch_remote();

// channels::shown() -> the terminal on the screen (0 before take_screen);
// QKernel's keyboard driver gives it as the key of every keyboard event.
// Modules, and programs of clearances 0 to 2 (as show: to bring back the one
// that was there).
Terminal shown();

// channels::scroll(lines): the shown terminal's view lines further back
// (negative: forward, towards its newest line, where it follows what is
// written again). QKernel's keyboard driver calls it for Shift+PageUp and
// Shift+PageDown. Modules only.
void scroll(std::int32_t lines);

// For QKernel, once the modules are there (qos/kernel/screen.h):
// channels::take_screen(cursor) makes what is on the screen terminal 0's
// first lines (cursor: where QKernel's next character would go, row * 80
// + column) and draws from then on; channels::console_write(text) adds
// QKernel's output to terminal 0 (QKernel also sends it to the serial
// port). Modules only.
void take_screen(std::uint32_t cursor);
void console_write(std::string_view text);

// channels::font_rows(character, into) -> how many rows the screen's font
// has (16 usually; 0 if it has none: not read from the VGA at the boot),
// and character's rows put into into, a byte each, the leftmost pixel in
// bit 7 (into: at least FONT_MOST_ROWS bytes). The font is 8 pixels wide,
// CP437, as the BIOS left it. For programs that draw letters themselves.
constexpr std::uint32_t FONT_WIDTH = 8;
constexpr std::uint32_t FONT_MOST_ROWS = 32;
std::uint32_t font_rows(std::uint8_t character, std::span<char> into);

} // namespace channels
