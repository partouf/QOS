// sh: a minimal shell. Reads one command a line from its standard input
// after the prompt "$ ", and runs it. From a terminal it edits the line
// itself (the terminal in raw mode while it reads, back to its modes while
// a program runs): typed characters echoed, Backspace, Up and Down through
// the last HISTORY_SIZE commands (the line being typed comes back below
// the newest), Ctrl+C drops the line, Ctrl+D on an empty line ends the
// shell. From a file it reads plain lines.
//
// A command is a program's path ("./bin/ls", "bin/ls" or "/bin/ls") and
// its arguments. Words are separated by spaces and tabs, except inside
// double quotes ("two words" is one argument, "" an empty one); \" is a
// double quote that neither starts nor ends one, inside quotes and out.
// Nothing else is special yet: a single quote, a backquote and any other
// backslash are part of the word. A line with an unclosed double quote is
// refused. The program runs only on a shared core (Sharing::ONLY: "no
// free processor" if there is none), with the shell's streams, limits and
// group; the shell waits for it, resting in between so the core's other
// programs go on, and says so when it ends with an exit code other than 0.
// "exit" or the end of the input ends the shell with 0.
#include "qos/modules/channels.h"
#include "qos/runtime/print.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sh::detail {

constexpr std::uint32_t REST_MICROSECONDS = 10000;	// between two looks at the program
constexpr std::size_t HISTORY_SIZE = 64;
constexpr char ESCAPE = 0x1B;
constexpr char DELETE = 0x7F;		// Backspace in raw mode
constexpr char CONTROL_C = 0x03;
constexpr char CONTROL_D = 0x04;

// The commands run, oldest first
class History {
public:
	// A command run: kept, unless it is the newest already
	void add(const std::string &command)
	{
		if (!entries_.empty() && entries_.back() == command) {
			return;
		}
		if (entries_.size() == HISTORY_SIZE) {
			entries_.erase(entries_.begin());
		}
		entries_.push_back(command);
	}
	std::size_t size() const { return entries_.size(); }
	const std::string &operator[](const std::size_t index) const { return entries_[index]; }

private:
	std::vector<std::string> entries_;
};

// The next byte of the standard input; false at the end
bool read_byte(char &byte)
{
	return qos::runtime::stream::in().read(std::span<char>{&byte, 1}) == 1;
}

void show(const std::string_view text)
{
	qos::runtime::stream::out().write(text);
	qos::runtime::stream::out().flush();
}

// Take back what the line shows: '\b' at a terminal's end removes a character
void erase(const std::string &line)
{
	show(std::string(line.size(), '\b'));
}

// The next line typed on the terminal (in raw mode), edited here; false at
// the end (Ctrl+D on an empty line, or no more input)
bool edit_line(std::string &line, const History &history)
{
	using namespace std::literals;
	line.clear();
	std::string draft;	// what was typed before going up into the history
	std::size_t shown = history.size();	// history.size(): the line being typed
	char byte;
	while (read_byte(byte)) {
		if (byte == '\n' || byte == '\r') {
			show("\n"sv);
			return true;
		}
		if (byte == DELETE || byte == '\b') {
			if (!line.empty()) {
				line.pop_back();
				show("\b"sv);
			}
		} else if (byte == CONTROL_C) {
			show("^C\n"sv);
			line.clear();
			return true;
		} else if (byte == CONTROL_D) {
			if (line.empty()) {
				show("\n"sv);
				return false;
			}
		} else if (byte == ESCAPE) {
			char introducer;
			char key;
			if (!read_byte(introducer) || !read_byte(key) || (introducer != '[' && introducer != 'O')) {
				continue;	// other sequences are ignored
			}
			std::size_t wanted = shown;
			if (key == 'A' && shown > 0) {
				wanted = shown - 1;
			} else if (key == 'B' && shown < history.size()) {
				wanted = shown + 1;
			}
			if (wanted == shown) {
				continue;
			}
			if (shown == history.size()) {
				draft = line;
			}
			erase(line);
			shown = wanted;
			line = shown == history.size() ? draft : history[shown];
			show(line);
		} else if (static_cast<unsigned char>(byte) >= ' ') {
			line.push_back(byte);
			show(std::string_view{&byte, 1});
		}
	}
	return false;
}

// The next line of the standard input without its '\n'; false at the end
bool read_line(std::string &line)
{
	line.clear();
	char byte;
	while (qos::runtime::stream::in().read(std::span<char>{&byte, 1}) == 1) {
		if (byte == '\n') {
			return true;
		}
		line.push_back(byte);
	}
	return !line.empty();
}

// text without the blanks around it
std::string_view trimmed(std::string_view text)
{
	constexpr std::string_view BLANKS = " \t\r";
	const auto first = text.find_first_not_of(BLANKS);
	if (first == std::string_view::npos) {
		return {};
	}
	text.remove_prefix(first);
	return text.substr(0, text.find_last_not_of(BLANKS) + 1);
}

// The words of command into words: false (words incomplete) if a double
// quote isn't closed
bool split_words(const std::string_view command, std::vector<std::string> &words)
{
	words.clear();
	std::string word;
	bool in_word = false;	// "" makes a word too, empty
	bool quoted = false;
	for (std::size_t i = 0; i < command.size(); ++i) {
		const char c = command[i];
		if (c == '\\' && i + 1 < command.size() && command[i + 1] == '"') {
			word.push_back('"');
			in_word = true;
			++i;
		} else if (c == '"') {
			quoted = !quoted;
			in_word = true;
		} else if (!quoted && (c == ' ' || c == '\t')) {
			if (in_word) {
				words.push_back(word);
				word.clear();
				in_word = false;
			}
		} else {
			word.push_back(c);
			in_word = true;
		}
	}
	if (in_word) {
		words.push_back(word);
	}
	return !quoted;
}

// The path QOS knows: "./bin/ls" and "/bin/ls" are "bin/ls"
std::string_view program_path(std::string_view command)
{
	using namespace std::literals;
	while (command.starts_with("./"sv)) {
		command.remove_prefix(2);
	}
	while (command.starts_with('/')) {
		command.remove_prefix(1);
	}
	return command;
}

// Run the program at path with arguments on a shared core and wait for it
// to end
void run(const std::string_view path, const std::span<const std::string_view> arguments)
{
	const auto started = qos::runtime::run(path, arguments, qos::run::Sharing::ONLY);
	if (!started) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: {}: {}", path, qos::runtime::describe(started.error()));
		return;
	}
	auto status = qos::runtime::status(*started);
	while (status.status == qos::run::Status::RUNNING) {
		qos::runtime::rest(REST_MICROSECONDS);
		status = qos::runtime::status(*started);
	}
	if (status.status == qos::run::Status::ENDED && status.exit_code != 0) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: {}: exit code {}", path, status.exit_code);
	}
}

} // namespace sh::detail

int main()
{
	using namespace std::literals;
	std::string line;
	std::vector<std::string> words;
	std::vector<std::string_view> arguments;
	sh::detail::History history;
	// from a terminal: raw mode while reading a line, its own modes otherwise
	const auto modes = channels::mode(channels::IN);
	const bool from_terminal = modes != channels::NO_MODES;
	for (;;) {
		sh::detail::show("$ "sv);
		bool more = false;
		if (from_terminal) {
			static_cast<void>(channels::set_mode(channels::IN, channels::MODE_CR_TO_NL));
			more = sh::detail::edit_line(line, history);
			static_cast<void>(channels::set_mode(channels::IN, modes));
		} else {
			more = sh::detail::read_line(line);
		}
		if (!more) {
			break;
		}
		const auto command = sh::detail::trimmed(line);
		if (command.empty()) {
			continue;
		}
		history.add(std::string{command});
		if (command == "exit"sv) {
			break;
		}
		if (!sh::detail::split_words(command, words)) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: a double quote isn't closed: {}", command);
			continue;
		}
		arguments.assign(words.begin() + 1, words.end());
		sh::detail::run(sh::detail::program_path(words.front()), arguments);
	}
	return 0;
}
