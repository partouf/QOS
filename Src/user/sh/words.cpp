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

bool split(const std::string_view command, std::vector<std::string> &words, const Lookup lookup)
{
	words.clear();
	std::string word;
	bool in_word = false;	// "" makes a word too, empty
	bool quoted = false;
	for (std::size_t i = 0; i < command.size(); ++i) {
		const char c = command[i];
		if (c == '\\' && i + 1 < command.size() && (command[i + 1] == '"' || command[i + 1] == '$')) {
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
