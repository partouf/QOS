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

// The variable at command[at] (just after its '$'): its name, and in end
// the index after it ("NAME" or "{NAME}"); an empty name if there is none
std::string_view variable_at(const std::string_view command, const std::size_t at, std::size_t &end)
{
	const bool braced = at < command.size() && command[at] == '{';
	const std::size_t start = braced ? at + 1 : at;
	std::size_t stop = start;
	if (stop < command.size() && command[stop] == '?') {
		++stop;	// the special parameter ?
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
// and the characters of ';', "&&" and "||"
bool is_escapable(const char c)
{
	return c == '"' || c == '$' || c == ';' || c == '&' || c == '|';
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

bool split(const std::string_view command, std::vector<std::string> &words, const Lookup lookup)
{
	words.clear();
	std::string word;
	bool in_word = false;	// "" makes a word too, empty
	bool quoted = false;
	for (std::size_t i = 0; i < command.size(); ++i) {
		const char c = command[i];
		if (c == '\'' && !quoted) {
			// all up to the next single quote, as it is
			const auto end = command.find('\'', i + 1);
			if (end == std::string_view::npos) {
				return false;
			}
			word.append(command.substr(i + 1, end - i - 1));
			in_word = true;
			i = end;
		} else if (c == '\\' && i + 1 < command.size() && detail::is_escapable(command[i + 1])) {
			word.push_back(command[i + 1]);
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
		} else if (c == '$') {
			std::size_t end = 0;
			const auto name = detail::variable_at(command, i + 1, end);
			const auto value = name.empty() ? std::nullopt : lookup(name);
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
	if (in_word) {
		words.push_back(word);
	}
	return !quoted;
}

} // namespace sh::words
