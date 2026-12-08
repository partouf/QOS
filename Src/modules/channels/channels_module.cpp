// The ring 0 module channels: where a program's standard streams lead
// (interface: qos/modules/channels.h). QKernel loads it from the file
// channels, after fs (it imports from it).
//
// A table of connections (program, channel -> terminal or file); a channel
// without one has the default (OUT and ERR: terminal 0, IN: nothing).
// Terminal 0 is reached through QKernel's debug::print (which, like all of
// QKernel's screen output, also goes to the serial port, then comes back
// here through console_write); files go through fs::read and fs::write,
// with the offset kept here.
//
// The terminals: each keeps the last MAX_LINES lines written to it, as text
// (a std::deque<std::string>: the newest line may be unfinished), with its
// own lock. One of them is on the screen (shown); QKernel hands the screen
// over with take_screen once the modules are there, and from then on this
// module draws: straight into VGA text memory, wrapping at 80 columns, the
// newest lines_per_screen rows, or earlier ones while the view is scrolled
// back (scrolled_back: lines between the last one shown and the newest; 0
// follows the output). The screen's state has a lock of its own, taken
// after a terminal's. The calling program comes from
// programs::current(); the module subscribes to programs::TOPIC and forgets
// a program's connections at the start of its next call after the program
// ended.
//
// Programs on several processors call it at once. The table has a lock,
// held only for searching, claiming, filling and clearing entries, never
// during fs or the screen. A connection is made before its program runs
// (connect_*, by the starter) and cleared after it ended (forget_ended), so
// while it runs only the program's own calls (on its one processor) use
// its entry: its offset needs no lock.
#include "qos/io.h"
#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/abi/module_api.h"
#include "key_sequences.h"
#include "qos/modules/uptime.h"
#include "qos/modules/channels.h"
#include "qos/modules/debug.h"
#include "qos/modules/events.h"
#include "qos/modules/fs.h"
#include "qos/modules/keyboard.h"
#include "qos/modules/programs.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>

namespace channels::detail {

constexpr std::uint32_t CONNECTIONS = 32;
constexpr std::uint32_t MAX_PATH = 64;

enum class Kind : std::uint8_t {
	NONE,		// free slot
	CONSOLE,	// connect_console: OUT and ERR to terminal 0, IN nothing
	TERMINAL,	// attach_terminal: to the terminal, IN from the keyboard
	FILE,
};

struct Connection {
	Kind kind;
	std::uint32_t program;
	std::uint32_t channel;
	std::uint32_t terminal;	// TERMINAL
	bool has_read;	// TERMINAL's IN: read at least once, so its keys are kept
	char path[MAX_PATH];
	std::uint32_t path_length;
	std::uint32_t offset;	// where the next byte is written or read

	std::string_view path_view() const { return {path, path_length}; }
};

// No member initialisers: zero, in .bss
Connection connections[CONNECTIONS];
qos::SpinLock table_lock;	// the entries' kind, program and channel
std::uint32_t mailbox;	// programs::TOPIC

// ---- The terminals ----

constexpr std::size_t MAX_LINES = 500;
constexpr std::uint32_t COLUMNS = 80;	// VGA text mode
constexpr std::uint32_t SCREEN_LINES = 25;
constexpr std::uintptr_t VGA_TEXT = 0xB8000;
constexpr std::uint16_t ATTRIBUTE = 0x0700;	// light grey on black
constexpr std::uint16_t BLANK = ATTRIBUTE | ' ';
constexpr std::uint32_t TAB_WIDTH = 8;
constexpr std::uint16_t CRTC_INDEX = 0x3D4;
constexpr std::uint16_t CRTC_DATA = 0x3D5;

struct Terminal {
	std::deque<std::string> lines{std::string{}};	// at least one: the last is unfinished (no '\n' yet)
	std::uint32_t lines_per_screen = SCREEN_LINES;
	std::size_t scrolled_back = 0;	// lines between the last one shown and the newest
	qos::SpinLock lock;	// this terminal's
	// Typed while it was shown (input_lock): the line being typed, and the
	// lines ended with Enter that no read took yet
	std::string typing;
	std::string typed;
	// A copy of what is written to it, kept once watched (watch: a remote
	// terminal's server sends it on; take_output hands it out), under lock
	bool is_watched = false;
	std::string watched_output;
	// Its input modes (input_lock), and in raw mode the last key pressed,
	// for the CHAR event that follows it (KEY_DOWN and CHAR come apart)
	std::uint32_t modes = DEFAULT_MODES;
	qos::channels::keys::Modes key_modes{};	// what the output side switched (DECCKM: not yet)
	std::uint32_t last_key = 0;
	std::uint32_t last_modifiers = 0;
	bool last_key_sent = true;	// its bytes are in already: the CHAR after it is dropped
};

constexpr std::size_t MAX_TYPING = 255;	// characters in one line
constexpr std::size_t MAX_TYPED = 4096;	// lines no read took: more is dropped
constexpr std::size_t MAX_WATCHED = 16384;	// written and not taken yet: the oldest is dropped

// The keyboard's characters (keyboard::TOPIC), taken from the mailbox by
// whichever read waits, each for the terminal that was shown when it was
// typed (the event's key)
std::uint32_t keys_mailbox;
qos::SpinLock input_lock;	// the mailbox and every terminal's typing; taken before a terminal's lock

// Made by init() (a module has no global constructors)
Terminal *terminals[TERMINALS];

// The screen: which terminal it shows, where that one's next character
// goes and where its unfinished line starts (for '\r')
qos::SpinLock screen_lock;	// taken after a terminal's lock
bool has_screen;	// take_screen() was called
std::uint32_t shown;
std::uint32_t cursor;	// row * COLUMNS + column
std::uint32_t line_start;

// Add text to a terminal (its lock held): '\n' ends the line, '\r' clears
// the unfinished one, '\b' takes its last character, '\f' (form feed)
// starts a new page: every line gone (a program that redraws itself:
// test/tasklist)
void add(Terminal &terminal, const std::string_view text)
{
	for (const char c : text) {
		auto &line = terminal.lines.back();
		switch (c) {
		case '\n':
			terminal.lines.emplace_back();
			if (terminal.lines.size() > MAX_LINES) {
				terminal.lines.pop_front();
			}
			if (terminal.scrolled_back != 0 && terminal.scrolled_back + 1 < terminal.lines.size()) {
				++terminal.scrolled_back;	// the view stays where it is
			}
			break;
		case '\r':
			line.clear();
			break;
		case '\b':
			if (!line.empty()) {
				line.pop_back();
			}
			break;
		case '\f':
			terminal.lines.clear();
			terminal.lines.emplace_back();
			terminal.scrolled_back = 0;
			break;
		default:
			line.push_back(c);
			break;
		}
	}
}

// ---- Drawing (screen_lock held) ----

volatile std::uint16_t &cell(const std::uint32_t index)
{
	return reinterpret_cast<volatile std::uint16_t *>(VGA_TEXT)[index];
}

void set_hardware_cursor(const std::uint32_t position)
{
	qos::outb(CRTC_INDEX, 0x0F);
	qos::outb(CRTC_DATA, static_cast<std::uint8_t>(position));
	qos::outb(CRTC_INDEX, 0x0E);
	qos::outb(CRTC_DATA, static_cast<std::uint8_t>(position >> 8));
}

void scroll_screen(const std::uint32_t lines_per_screen)
{
	for (std::uint32_t i = 0; i < (lines_per_screen - 1) * COLUMNS; ++i) {
		cell(i) = cell(i + COLUMNS);
	}
	for (std::uint32_t i = (lines_per_screen - 1) * COLUMNS; i < lines_per_screen * COLUMNS; ++i) {
		cell(i) = BLANK;
	}
	cursor -= COLUMNS;
	line_start = line_start >= COLUMNS ? line_start - COLUMNS : 0;
}

void put_cell(const std::uint16_t value, const std::uint32_t lines_per_screen)
{
	cell(cursor++) = value;
	if (cursor >= lines_per_screen * COLUMNS) {
		scroll_screen(lines_per_screen);
	}
}

// One character onto the screen, as add() keeps it in the text
void paint(const char c, const std::uint32_t lines_per_screen)
{
	switch (c) {
	case '\n':
		// a line that just filled its last row is already on the next one
		if (cursor % COLUMNS != 0 || cursor == line_start) {
			cursor += COLUMNS - cursor % COLUMNS;
			if (cursor >= lines_per_screen * COLUMNS) {
				scroll_screen(lines_per_screen);
			}
		}
		line_start = cursor;
		break;
	case '\r':
		while (cursor > line_start) {
			cell(--cursor) = BLANK;
		}
		break;
	case '\b':
		if (cursor > line_start) {
			cell(--cursor) = BLANK;
		}
		break;
	case '\t':
		do {
			put_cell(BLANK, lines_per_screen);
		} while ((cursor - line_start) % TAB_WIDTH != 0);
		break;
	default:
		put_cell(static_cast<std::uint16_t>(ATTRIBUTE | static_cast<unsigned char>(c)), lines_per_screen);
		break;
	}
}

// The rows a line takes on the screen
std::uint32_t rows_of(const std::string &line)
{
	std::uint32_t width = 0;
	for (const char c : line) {
		width = c == '\t' ? (width / TAB_WIDTH + 1) * TAB_WIDTH : width + 1;
	}
	return width == 0 ? 1 : (width + COLUMNS - 1) / COLUMNS;
}

// Draw the terminal anew: the lines that fill the screen up to the last one
// in view (the newest, unless scrolled back)
void redraw(const Terminal &terminal)
{
	const auto lines_per_screen = terminal.lines_per_screen;
	for (std::uint32_t i = 0; i < lines_per_screen * COLUMNS; ++i) {
		cell(i) = BLANK;
	}
	cursor = 0;
	line_start = 0;
	const std::size_t end = terminal.lines.size() - terminal.scrolled_back;
	std::size_t first = end;
	std::uint32_t rows = 0;
	while (first > 0 && rows + rows_of(terminal.lines[first - 1]) <= lines_per_screen) {
		rows += rows_of(terminal.lines[--first]);
	}
	if (first == end && end > 0) {
		first = end - 1;	// one line longer than the screen: its end
	}
	for (std::size_t i = first; i < end; ++i) {
		for (const char c : terminal.lines[i]) {
			paint(c, lines_per_screen);
		}
		if (i + 1 < end) {
			paint('\n', lines_per_screen);
		}
	}
	// while scrolled back the cursor is off the screen
	set_hardware_cursor(terminal.scrolled_back == 0 ? cursor : lines_per_screen * COLUMNS);
}

// Write text to a terminal, and to the screen if it is shown there
void write_to(const std::uint32_t index, const std::string_view text)
{
	if (index >= TERMINALS || terminals[index] == nullptr) {
		return;
	}
	auto &terminal = *terminals[index];
	const qos::SpinLock::Hold hold{terminal.lock};
	add(terminal, text);
	if (terminal.is_watched) {
		terminal.watched_output += text;
		if (terminal.watched_output.size() > MAX_WATCHED) {
			terminal.watched_output.erase(0, terminal.watched_output.size() - MAX_WATCHED);
		}
	}
	const qos::SpinLock::Hold screen{screen_lock};
	if (has_screen && shown == index && terminal.scrolled_back == 0) {
		if (text.find('\f') != std::string_view::npos) {
			redraw(terminal);	// a new page: drawn from its lines
			return;
		}
		for (const char c : text) {
			paint(c, terminal.lines_per_screen);
		}
		set_hardware_cursor(cursor);
	}
}

std::uint32_t init(const qos::module_api::Environment &)
{
	for (auto &terminal : terminals) {
		terminal = new Terminal;
	}
	mailbox = events::new_mailbox();
	const auto topic = events::find_topic(programs::TOPIC);
	keys_mailbox = events::new_mailbox();
	const auto keys = events::find_topic(keyboard::TOPIC);
	return mailbox == events::NONE || events::subscribe(mailbox, topic, events::ANY) == events::NONE
		|| keys_mailbox == events::NONE || events::subscribe(keys_mailbox, keys, events::ANY) == events::NONE ? 1 : 0;
}

// Output to a terminal: terminal 0 through QKernel (also to the serial
// port, then back through console_write), the others directly
void output(const std::uint32_t index, const std::string_view text)
{
	if (index == 0) {
		debug::print(text);
	} else {
		write_to(index, text);
	}
}

// One typed character into a terminal's line, echoed (input_lock held)
void type(const std::uint32_t index, const char c)
{
	auto &terminal = *terminals[index];
	if (c == '\n') {
		if (terminal.typed.size() + terminal.typing.size() < MAX_TYPED) {
			terminal.typed += terminal.typing;
			terminal.typed += '\n';
		}
		terminal.typing.clear();
		output(index, "\n");
	} else if (c == '\b') {
		if (!terminal.typing.empty()) {
			terminal.typing.pop_back();
			output(index, "\b");
		}
	} else if ((c >= ' ' && c <= '~') || c == '\t') {
		if (terminal.typing.size() < MAX_TYPING) {
			terminal.typing.push_back(c);
			output(index, std::string_view{&c, 1});
		}
	}
}

// Whether a program reads the terminal (an IN attached to it that it read
// from): only then is what is typed there kept and echoed (a program that
// takes the keys itself, like bin/typing, never reads its IN)
bool has_reader(const std::uint32_t index)
{
	const qos::SpinLock::Hold hold{table_lock};
	for (const auto &connection : connections) {
		if (connection.kind == Kind::TERMINAL && connection.channel == IN && connection.terminal == index
			&& connection.has_read) {
			return true;
		}
	}
	return false;
}

// Bytes into a raw terminal's input: Enter's '\r' as '\n' with MODE_CR_TO_NL,
// printable ones echoed with MODE_ECHO (input_lock held)
void add_raw(const std::uint32_t index, const std::string_view bytes)
{
	auto &terminal = *terminals[index];
	for (char c : bytes) {
		if (terminal.typed.size() >= MAX_TYPED) {
			return;
		}
		if (c == '\r' && (terminal.modes & MODE_CR_TO_NL) != 0) {
			c = '\n';
		}
		terminal.typed += c;
		if ((terminal.modes & MODE_ECHO) != 0 && ((c >= ' ' && c <= '~') || c == '\n')) {
			output(index, std::string_view{&c, 1});
		}
	}
}

// What QOS keeps for itself: Alt+F1 .. Alt+F8 (terminals), Shift+PageUp /
// PageDown (scrollback)
bool is_kept_by_qos(const std::uint32_t key, const std::uint32_t modifiers)
{
	return ((modifiers & keyboard::ALT) != 0 && key >= keyboard::key::F1 && key < keyboard::key::F1 + TERMINALS)
		|| ((modifiers & keyboard::SHIFT) != 0
			&& (key == keyboard::key::PAGE_UP || key == keyboard::key::PAGE_DOWN));
}

// A key event for a terminal in raw mode: its bytes, as an xterm sends them
// (key_sequences.h). A KEY_DOWN whose key sends bytes by itself (arrows,
// Enter, Ctrl+letter) sends them; one that types a character waits for the
// CHAR after it (input_lock held)
void raw_key(const std::uint32_t index, const events::Event &event)
{
	auto &terminal = *terminals[index];
	std::string bytes;
	if (event.kind == keyboard::KEY_DOWN) {
		terminal.last_key = keyboard::key_of(event.data[0]);
		terminal.last_modifiers = keyboard::modifiers(event.data[1]);
		terminal.last_key_sent = is_kept_by_qos(terminal.last_key, terminal.last_modifiers)
			|| qos::channels::keys::sequence(terminal.last_key, terminal.last_modifiers, 0, terminal.key_modes, bytes);
	} else if (event.kind == keyboard::CHAR && !terminal.last_key_sent) {
		terminal.last_key_sent = true;
		qos::channels::keys::sequence(terminal.last_key, terminal.last_modifiers, keyboard::character(event.data[0]),
			terminal.key_modes, bytes);
	}
	add_raw(index, bytes);
}

// The keys pressed since, each for the terminal shown when it was typed
// (input_lock held)
void take_keys()
{
	events::Event event{};
	while (events::receive(keys_mailbox, event)) {
		if (event.key >= TERMINALS || !has_reader(event.key)) {
			continue;
		}
		if ((terminals[event.key]->modes & MODE_CANONICAL) == 0) {
			raw_key(event.key, event);
		} else if (event.kind == keyboard::CHAR) {
			type(event.key, keyboard::character(event.data[0]));
		}
	}
}

constexpr std::uint32_t KEY_WAIT_MICROSECONDS = 200;
constexpr std::uint32_t NO_TIME_LIMIT = 0xFFFFFFFF;

// Wait for input typed into the terminal (a whole line, or in raw mode any
// bytes), at most milliseconds (NO_TIME_LIMIT: for good), and give up to
// data's size of it; 0 if nothing came in time
std::uint32_t read_typed(const std::uint32_t index, const std::span<char> data, const std::uint32_t milliseconds)
{
	if (data.empty() || index >= TERMINALS) {
		return 0;
	}
	auto &terminal = *terminals[index];
	const auto start = uptime::milliseconds();
	for (;;) {
		{
			const qos::SpinLock::Hold hold{input_lock};
			take_keys();
			if (!terminal.typed.empty()) {
				const auto count = terminal.typed.size() < data.size() ? terminal.typed.size() : data.size();
				memcpy(data.data(), terminal.typed.data(), count);
				terminal.typed.erase(0, count);
				return count;
			}
		}
		if (milliseconds != NO_TIME_LIMIT && uptime::milliseconds() - start >= milliseconds) {
			return 0;
		}
		uptime::nap(KEY_WAIT_MICROSECONDS);	// keys come in on the boot processor; on a shared core the others run meanwhile
	}
}

// Forget the connections of programs that ended; a terminal one read from
// gets its default modes back (for the next program there)
void forget_ended()
{
	events::Event event{};
	while (events::receive(mailbox, event)) {
		if (event.kind != programs::ENDED) {
			continue;	// LOST: a program's connections stay until the table is full
		}
		bool reset[TERMINALS] = {};
		{
			const qos::SpinLock::Hold hold{table_lock};
			for (auto &connection : connections) {
				if (connection.kind != Kind::NONE && connection.program == event.key) {
					if (connection.kind == Kind::TERMINAL && connection.channel == IN) {
						reset[connection.terminal] = true;
					}
					connection.kind = Kind::NONE;
				}
			}
		}
		const qos::SpinLock::Hold hold{input_lock};	// taken before table_lock elsewhere: not inside it
		for (std::uint32_t index = 0; index < TERMINALS; ++index) {
			if (reset[index] && terminals[index] != nullptr) {
				terminals[index]->modes = DEFAULT_MODES;
				terminals[index]->key_modes = {};
			}
		}
	}
}

// The caller holds table_lock
Connection *find_held(const std::uint32_t program, const std::uint32_t channel)
{
	for (auto &connection : connections) {
		if (connection.kind != Kind::NONE && connection.program == program && connection.channel == channel) {
			return &connection;
		}
	}
	return nullptr;
}

// The calling program's connection for channel, nullptr if none. Its entry
// stays as it is while the program runs (see the top), so the caller may
// use it without the lock.
Connection *find(const std::uint32_t program, const std::uint32_t channel)
{
	const qos::SpinLock::Hold hold{table_lock};
	return find_held(program, channel);
}

// The caller holds table_lock; nullptr if the table is full
Connection *find_or_claim_held(const std::uint32_t program, const std::uint32_t channel)
{
	if (auto *existing = find_held(program, channel)) {
		return existing;
	}
	for (auto &connection : connections) {
		if (connection.kind == Kind::NONE) {
			connection.program = program;
			connection.channel = channel;
			return &connection;
		}
	}
	return nullptr;
}

} // namespace channels::detail

std::uint32_t channels::write(const std::uint32_t channel, const std::span<const char> data)
{
	detail::forget_ended();
	if (channel >= COUNT) {
		return 0;
	}
	auto *connection = detail::find(programs::current(), channel);
	if (connection == nullptr || connection->kind != detail::Kind::FILE) {
		if (channel == IN) {
			return 0;
		}
		const auto terminal = connection != nullptr && connection->kind == detail::Kind::TERMINAL ? connection->terminal : 0;
		detail::output(terminal, std::string_view{data.data(), data.size()});
		return data.size();
	}
	const auto written = fs::write(connection->path_view(), connection->offset, data);
	if (written == fs::NO_SIZE) {
		return 0;
	}
	connection->offset += written;
	return written;
}

std::uint32_t channels::read(const std::uint32_t channel, const std::span<char> data)
{
	detail::forget_ended();
	auto *connection = channel < COUNT ? detail::find(programs::current(), channel) : nullptr;
	if (connection != nullptr && connection->kind == detail::Kind::TERMINAL) {
		if (!connection->has_read) {
			const qos::SpinLock::Hold hold{detail::table_lock};	// has_reader reads it
			connection->has_read = true;
		}
		return detail::read_typed(connection->terminal, data, detail::NO_TIME_LIMIT);
	}
	if (connection == nullptr || connection->kind != detail::Kind::FILE) {
		return 0;	// the console gives nothing
	}
	const auto count = fs::read(connection->path_view(), connection->offset, data);
	if (count == fs::NO_SIZE) {
		return 0;
	}
	connection->offset += count;
	return count;
}

namespace channels::detail {

// The calling program's connection for channel if it reads a terminal,
// marked as read from (so the terminal's keys are kept); nullptr if not
Connection *terminal_input(const std::uint32_t channel)
{
	forget_ended();
	auto *connection = channel < COUNT ? find(programs::current(), channel) : nullptr;
	if (connection == nullptr || connection->kind != Kind::TERMINAL) {
		return nullptr;
	}
	if (!connection->has_read) {
		const qos::SpinLock::Hold hold{table_lock};	// has_reader reads it
		connection->has_read = true;
	}
	return connection;
}

} // namespace channels::detail

bool channels::set_mode(const std::uint32_t channel, const std::uint32_t modes)
{
	const auto *connection = detail::terminal_input(channel);
	if (connection == nullptr) {
		return false;
	}
	auto &terminal = *detail::terminals[connection->terminal];
	const qos::SpinLock::Hold hold{detail::input_lock};
	if ((modes & MODE_CANONICAL) == 0 && (terminal.modes & MODE_CANONICAL) != 0) {
		terminal.typed += terminal.typing;	// what is typed so far: read() gives it now
		terminal.typing.clear();
	}
	terminal.modes = modes & DEFAULT_MODES;
	terminal.last_key_sent = true;
	return true;
}

std::uint32_t channels::mode(const std::uint32_t channel)
{
	const auto *connection = detail::terminal_input(channel);
	if (connection == nullptr) {
		return NO_MODES;
	}
	const qos::SpinLock::Hold hold{detail::input_lock};
	return detail::terminals[connection->terminal]->modes;
}

std::uint32_t channels::available(const std::uint32_t channel)
{
	const auto *connection = detail::terminal_input(channel);
	if (connection == nullptr) {
		return NO_MODES;
	}
	const qos::SpinLock::Hold hold{detail::input_lock};
	detail::take_keys();
	return static_cast<std::uint32_t>(detail::terminals[connection->terminal]->typed.size());
}

std::uint32_t channels::read_within(const std::uint32_t channel, const std::span<char> data, const std::uint32_t milliseconds)
{
	const auto *connection = detail::terminal_input(channel);
	if (connection == nullptr) {
		return channels::read(channel, data);	// a file: as read()
	}
	return detail::read_typed(connection->terminal, data, milliseconds);
}

namespace channels::detail {

bool connect(const std::uint32_t program, const std::uint32_t channel, const Kind kind, const std::uint32_t terminal)
{
	forget_ended();
	if (channel >= COUNT || program == programs::NONE || terminal >= TERMINALS) {
		return false;
	}
	const qos::SpinLock::Hold hold{table_lock};
	auto *connection = find_or_claim_held(program, channel);
	if (connection == nullptr) {
		return false;
	}
	connection->kind = kind;
	connection->terminal = terminal;
	connection->has_read = false;
	return true;
}

} // namespace channels::detail

bool channels::connect_console(const std::uint32_t program, const std::uint32_t channel)
{
	return detail::connect(program, channel, detail::Kind::CONSOLE, 0);
}

bool channels::attach_terminal(const std::uint32_t program, const std::uint32_t channel, const std::uint32_t terminal)
{
	return detail::connect(program, channel, detail::Kind::TERMINAL, terminal);
}

bool channels::show(const std::uint32_t index)
{
	if (index >= TERMINALS || detail::terminals[index] == nullptr) {
		return false;
	}
	auto &terminal = *detail::terminals[index];
	const qos::SpinLock::Hold hold{terminal.lock};
	const qos::SpinLock::Hold screen{detail::screen_lock};
	if (!detail::has_screen) {
		return false;
	}
	detail::shown = index;
	detail::redraw(terminal);
	return true;
}

std::uint32_t channels::terminal_of(const std::uint32_t channel)
{
	detail::forget_ended();
	if (channel >= COUNT) {
		return NOT_A_TERMINAL;
	}
	const auto *connection = detail::find(programs::current(), channel);
	if (connection == nullptr) {
		return channel == IN ? NOT_A_TERMINAL : 0;	// IN: nothing by default
	}
	switch (connection->kind) {
	case detail::Kind::TERMINAL:
		return connection->terminal;
	case detail::Kind::CONSOLE:
		return channel == IN ? NOT_A_TERMINAL : 0;
	default:
		return NOT_A_TERMINAL;
	}
}

std::uint32_t channels::shown()
{
	const qos::SpinLock::Hold screen{detail::screen_lock};
	return detail::shown;
}

void channels::scroll(const std::int32_t lines)
{
	std::uint32_t index;
	{
		const qos::SpinLock::Hold screen{detail::screen_lock};
		if (!detail::has_screen) {
			return;
		}
		index = detail::shown;
	}
	auto &terminal = *detail::terminals[index];
	const qos::SpinLock::Hold hold{terminal.lock};
	const auto most = terminal.lines.size() - 1;	// the oldest line at the bottom
	const std::int64_t back = static_cast<std::int64_t>(terminal.scrolled_back) + lines;
	terminal.scrolled_back = back < 0 ? 0 : (static_cast<std::size_t>(back) > most ? most : static_cast<std::size_t>(back));
	const qos::SpinLock::Hold screen{detail::screen_lock};
	if (detail::shown == index) {
		detail::redraw(terminal);
	}
}

void channels::take_screen(const std::uint32_t screen_cursor)
{
	auto &terminal = *detail::terminals[0];
	const qos::SpinLock::Hold hold{terminal.lock};
	const qos::SpinLock::Hold screen{detail::screen_lock};
	if (detail::has_screen) {
		return;
	}
	// every row up to the cursor's a line (trailing blanks dropped); the
	// cursor's row, up to it, the unfinished one
	terminal.lines.clear();
	const auto cursor_row = screen_cursor / detail::COLUMNS < detail::SCREEN_LINES
		? screen_cursor / detail::COLUMNS : detail::SCREEN_LINES - 1;
	for (std::uint32_t row = 0; row <= cursor_row; ++row) {
		std::string line;
		const auto end = row == cursor_row ? screen_cursor % detail::COLUMNS : detail::COLUMNS;
		for (std::uint32_t column = 0; column < end; ++column) {
			line.push_back(static_cast<char>(detail::cell(row * detail::COLUMNS + column) & 0xFF));
		}
		while (row != cursor_row && !line.empty() && line.back() == ' ') {
			line.pop_back();
		}
		terminal.lines.push_back(std::move(line));
	}
	detail::cursor = cursor_row * detail::COLUMNS + screen_cursor % detail::COLUMNS;
	detail::line_start = cursor_row * detail::COLUMNS;
	detail::shown = 0;
	detail::has_screen = true;
}

void channels::console_write(const std::string_view text)
{
	detail::write_to(0, text);
}

bool channels::connect_file(const std::uint32_t program, const std::uint32_t channel, const std::string_view path,
	const bool append)
{
	detail::forget_ended();
	const auto size = fs::size(path);
	if (channel >= COUNT || program == programs::NONE || path.size() > detail::MAX_PATH || size == fs::NO_SIZE) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::table_lock};	// after fs::size: never during fs
	auto *connection = detail::find_or_claim_held(program, channel);
	if (connection == nullptr) {
		return false;
	}
	connection->kind = detail::Kind::FILE;
	memcpy(connection->path, path.data(), path.size());
	connection->path_length = path.size();
	connection->offset = append && channel != IN ? size : 0;	// IN is read from the start
	return true;
}

bool channels::watch(const std::uint32_t index)
{
	if (index >= TERMINALS || detail::terminals[index] == nullptr) {
		return false;
	}
	auto &terminal = *detail::terminals[index];
	const qos::SpinLock::Hold hold{terminal.lock};
	terminal.is_watched = true;
	return true;
}

std::uint32_t channels::take_output(const std::uint32_t index, const std::span<char> out)
{
	if (index >= TERMINALS || detail::terminals[index] == nullptr) {
		return 0;
	}
	auto &terminal = *detail::terminals[index];
	const qos::SpinLock::Hold hold{terminal.lock};
	const auto count = terminal.watched_output.size() < out.size() ? terminal.watched_output.size() : out.size();
	memcpy(out.data(), terminal.watched_output.data(), count);
	terminal.watched_output.erase(0, count);
	return count;
}

bool channels::inject(const std::uint32_t index, const std::span<const char> text)
{
	if (index >= TERMINALS || detail::terminals[index] == nullptr) {
		return false;
	}
	auto &terminal = *detail::terminals[index];
	const qos::SpinLock::Hold hold{detail::input_lock};
	if (terminal.typed.size() + text.size() >= detail::MAX_TYPED) {
		return false;
	}
	if ((terminal.modes & MODE_CANONICAL) == 0) {	// raw: the bytes as they are
		std::string bytes;
		for (std::size_t i = 0; i < text.size(); ++i) {
			bytes += text[i];
			if (text[i] == '\r' && i + 1 < text.size() && (text[i + 1] == '\n' || text[i + 1] == '\0')) {
				++i;	// a client's Enter: "\r\n" or "\r\0" is one '\r'
			}
		}
		const auto had_echo = terminal.modes & MODE_ECHO;
		terminal.modes &= ~MODE_ECHO;	// the client shows what it sends itself
		detail::add_raw(index, bytes);
		terminal.modes |= had_echo;
		return true;
	}
	for (const char c : text) {
		if (c != '\r') {	// "\r\n" from a client: lines end at '\n'
			terminal.typed += c;
		}
	}
	if (!terminal.typed.empty() && terminal.typed.back() != '\n') {
		terminal.typed += '\n';	// what came is a whole line
	}
	return true;
}

namespace channels::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<channels::write>("write"),
	qos::module_api::export_function<channels::read>("read"),
	qos::module_api::export_function<channels::set_mode>("set_mode"),
	qos::module_api::export_function<channels::mode>("mode"),
	qos::module_api::export_function<channels::available>("available"),
	qos::module_api::export_function<channels::read_within>("read_within"),
	qos::module_api::export_function<channels::connect_console>("connect_console", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::connect_file>("connect_file", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::attach_terminal>("attach_terminal", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::show>("show", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::scroll>("scroll", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::shown>("shown", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::terminal_of>("terminal_of"),
	qos::module_api::export_function<channels::watch>("watch", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::take_output>("take_output", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::inject>("inject", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::take_screen>("take_screen", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::console_write>("console_write", qos::module_api::MODULES_ONLY),
};

} // namespace channels::detail

QOS_MODULE("channels", channels::detail::EXPORTS, channels::detail::init);
