#include "words.h"

#include <cstddef>

namespace sh::words::detail {

bool is_name_start(const char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool is_name_part(const char c)
{
	return is_name_start(c) || (c >= '0' && c <= '9');
}

// ?, #, *, @, 0 .. 9: one character each
bool is_special(const char c)
{
	return c == '?' || c == '#' || c == '*' || c == '@' || (c >= '0' && c <= '9');
}

// The variable at command[at] (just after its '$'): its name, and in end
// the index after it ("NAME" or "{NAME}"); an empty name if there is none
std::string_view variable_at(const std::string_view command, const std::size_t at, std::size_t &end)
{
	const bool braced = at < command.size() && command[at] == '{';
	const std::size_t start = braced ? at + 1 : at;
	std::size_t stop = start;
	if (stop < command.size() && is_special(command[stop])) {
		++stop;	// a special parameter, or a script's argument
	} else if (stop < command.size() && is_name_start(command[stop])) {
		while (stop < command.size() && is_name_part(command[stop])) {
			++stop;
		}
	}
	if (stop == start || (braced && (stop == command.size() || command[stop] != '}'))) {
		return {};
	}
	end = braced ? stop + 1 : stop;
	return command.substr(start, stop - start);
}

// What a backslash in front makes a plain character: a double quote, a '$'
// and the characters of ';', "&&", "||", '|' and redirections
bool is_escapable(const char c)
{
	return c == '"' || c == '$' || c == ';' || c == '&' || c == '|' || c == '<' || c == '>';
}

// Calls at(i) for every character of line that is outside quotes and not
// after a backslash
template <typename At>
void for_each_plain(const std::string_view line, const At at)
{
	char quote = '\0';
	for (std::size_t i = 0; i < line.size(); ++i) {
		const char c = line[i];
		if (quote != '\'' && c == '\\' && i + 1 < line.size()) {
			++i;
		} else if (quote != '\0') {
			quote = c == quote ? '\0' : quote;
		} else if (c == '"' || c == '\'') {
			quote = c;
		} else {
			at(i);
		}
	}
}

} // namespace sh::words::detail

namespace sh::words {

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

bool split_list(const std::string_view line, std::vector<ListedCommand> &commands, std::string &error)
{
	commands.clear();
	auto connector = Connector::FIRST;
	std::size_t start = 0;
	bool quoted = false;
	// The command from start to end, joined by connector; false if it is empty
	const auto add = [&](const std::size_t end, const std::string_view next) {
		const auto text = trimmed(line.substr(start, end - start));
		if (text.empty()) {
			error = "a command is missing before '" + std::string{next} + "'";
			return false;
		}
		commands.push_back(ListedCommand{connector, text});
		return true;
	};
	bool single_quoted = false;
	for (std::size_t i = 0; i < line.size(); ++i) {
		const char c = line[i];
		if (single_quoted) {
			single_quoted = c != '\'';	// nothing else counts until it closes
		} else if (c == '\'' && !quoted) {
			single_quoted = true;
		} else if (c == '\\' && i + 1 < line.size()) {
			++i;	// what follows a backslash separates nothing
		} else if (c == '"') {
			quoted = !quoted;
		} else if (!quoted && (c == ';' || ((c == '&' || c == '|') && i + 1 < line.size() && line[i + 1] == c))) {
			const auto next = c == ';' ? Connector::ALWAYS : c == '&' ? Connector::IF_SUCCEEDED : Connector::IF_FAILED;
			const std::string_view symbol = c == ';' ? ";" : c == '&' ? "&&" : "||";
			if (!add(i, symbol)) {
				return false;
			}
			connector = next;
			i += symbol.size() - 1;
			start = i + 1;
		}
	}
	if (quoted || single_quoted) {
		error = quoted ? "a double quote isn't closed" : "a single quote isn't closed";
		return false;
	}
	const auto rest = trimmed(line.substr(start));
	if (rest.empty()) {
		if (connector == Connector::IF_SUCCEEDED || connector == Connector::IF_FAILED) {
			error = "a command is missing at the end";
			return false;
		}
		return true;	// a ';' at the end
	}
	commands.push_back(ListedCommand{connector, rest});
	return true;
}

bool split_pipeline(const std::string_view text, std::vector<std::string_view> &commands, std::string &error)
{
	commands.clear();
	std::size_t start = 0;
	detail::for_each_plain(text, [&](const std::size_t i) {
		if (text[i] == '|') {
			commands.push_back(trimmed(text.substr(start, i - start)));
			start = i + 1;
		}
	});
	commands.push_back(trimmed(text.substr(start)));
	for (const auto command : commands) {
		if (command.empty()) {
			error = "a command is missing beside '|'";
			return false;
		}
	}
	return true;
}

bool split(const std::string_view text, Command &command, const Lookup lookup, std::string &error)
{
	command = {};
	std::string word;
	bool in_word = false;	// "" makes a word too, empty
	bool quoted = false;
	Redirection *target = nullptr;	// what the next word is the file of
	const auto end_word = [&] {
		if (!in_word) {
			return;
		}
		if (target != nullptr) {
			target->path = word;
			target = nullptr;
		} else {
			command.words.push_back(word);
		}
		word.clear();
		in_word = false;
	};
	for (std::size_t i = 0; i < text.size(); ++i) {
		const char c = text[i];
		if (c == '\'' && !quoted) {
			// all up to the next single quote, as it is
			const auto end = text.find('\'', i + 1);
			if (end == std::string_view::npos) {
				error = "a quote isn't closed";
				return false;
			}
			word.append(text.substr(i + 1, end - i - 1));
			in_word = true;
			i = end;
		} else if (c == '\\' && i + 1 < text.size() && detail::is_escapable(text[i + 1])) {
			word.push_back(text[i + 1]);
			in_word = true;
			++i;
		} else if (c == '"') {
			quoted = !quoted;
			in_word = true;
		} else if (!quoted && (c == ' ' || c == '\t')) {
			end_word();
		} else if (!quoted && (c == '<' || c == '>')) {
			// "2>" only as a word of its own: "file2>x" writes file2's output
			const bool is_error = c == '>' && word == "2" && target == nullptr && text[i - 1] == '2'
				&& (i == 1 || text[i - 2] == ' ' || text[i - 2] == '\t');
			if (is_error) {
				word.clear();
				in_word = false;
			}
			end_word();
			const bool append = c == '>' && i + 1 < text.size() && text[i + 1] == '>';
			i += append ? 1 : 0;
			if (target != nullptr) {
				break;	// "> >"
			}
			if (i + 1 < text.size() && (text[i + 1] == '&' || text[i + 1] == '<')) {
				error = "'" + std::string{c} + std::string{text[i + 1]} + "' isn't there yet";
				return false;
			}
			target = c == '<' ? &command.in : is_error ? &command.err : &command.out;
			*target = Redirection{{}, append};
		} else if (c == '$') {
			std::size_t end = 0;
			const auto name = detail::variable_at(text, i + 1, end);
			const auto value = name.empty() ? std::nullopt : lookup(name);
			if (value && name == "@") {
				// "$@": each argument a word ("a$@b" with x y: "ax" "yb")
				std::string_view rest{*value};
				for (auto zero = rest.find('\0'); zero != std::string_view::npos; zero = rest.find('\0')) {
					word += rest.substr(0, zero);
					in_word = true;
					end_word();
					rest.remove_prefix(zero + 1);
				}
				word += rest;
				in_word = in_word || !rest.empty();
				i = end - 1;
				continue;
			}
			if (value) {
				word += *value;
				i = end - 1;
			} else {
				word.push_back(c);
			}
			in_word = true;
		} else {
			word.push_back(c);
			in_word = true;
		}
	}
	const bool names_file = target == nullptr || (in_word && !word.empty());
	end_word();
	if (quoted || !names_file) {
		error = quoted ? "a quote isn't closed" : "a file name is missing after '<' or '>'";
		return false;
	}
	return true;
}

} // namespace sh::words
