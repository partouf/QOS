// The text of config files (see qos/config_reader.h)
#include "qos/config_reader.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace qos::config::detail {

constexpr std::string_view BLANKS = " \t\r";

// The first word of line, taken off it; empty if there is none
std::string_view take_word(std::string_view &line)
{
	line.remove_prefix(std::min(line.find_first_not_of(BLANKS), line.size()));
	const auto word = line.substr(0, line.find_first_of(BLANKS));
	line.remove_prefix(word.size());
	return word;
}

// One of at most 32 bits: modules have no 64-bit division
void append_number(std::string &text, const std::int64_t number)
{
	if (number < 0) {
		text += '-';
	}
	char digits[10];
	const auto [end, error] = std::to_chars(digits, digits + sizeof(digits),
		static_cast<std::uint32_t>(number < 0 ? -number : number));
	text.append(digits, end);
}

} // namespace qos::config::detail

namespace qos::config {

std::optional<std::int64_t> number_in(std::string_view word)
{
	if (word.size() > 1 && word[0] == '+' && word[1] != '-') {
		word.remove_prefix(1);
	}
	std::int64_t number{};
	const auto *const last = word.data() + word.size();
	const auto [end, error] = std::from_chars(word.data(), last, number);
	return error == std::errc{} && end == last && !word.empty() ? std::optional{number} : std::nullopt;
}

bool Reader::next_line()
{
	while (!rest_.empty()) {
		const auto line = rest_.substr(0, rest_.find('\n'));
		rest_.remove_prefix(std::min(line.size() + 1, rest_.size()));
		++line_;
		words_ = line.substr(0, line.find('#'));
		auto words = words_;
		name_ = detail::take_word(words);
		if (!name_.empty()) {
			has_problem_ = false;
			return true;
		}
	}
	return false;
}

std::string_view Reader::word()
{
	return detail::take_word(words_);
}

bool Reader::on_or_off()
{
	return one_of<bool>({{"on", true}, {"off", false}});
}

std::int64_t Reader::number_within(const std::int64_t lowest, const std::int64_t highest)
{
	const auto given = word();
	const auto number = number_in(given);
	if (number && *number >= lowest && *number <= highest) {
		return *number;
	}
	std::string why;
	if (given.empty()) {
		why = "needs a number from ";
	} else {
		why = "'";
		why += given;
		why += "' is no number from ";
	}
	detail::append_number(why, lowest);
	why += " to ";
	detail::append_number(why, highest);
	refuse(why);
	return 0;
}

// known: the words it could be, each after a blank
void Reader::refuse_word(const std::string_view word, const std::string_view known)
{
	std::string why;
	if (word.empty()) {
		why = "needs one of:";
	} else {
		why = "'";
		why += word;
		why += "' is none of:";
	}
	why += known;
	refuse(why);
}

void Reader::refuse(const std::string_view why)
{
	if (has_problem_) {
		return;
	}
	has_problem_ = true;
	std::string text{name_};
	text += ": ";
	text += why;
	refuse_line(line_, std::move(text));
}

bool Reader::is_line_good()
{
	if (const auto more = word(); !more.empty()) {
		std::string why = "nothing comes after it, but '";
		why += more;
		why += "' does";
		refuse(why);
	}
	return !has_problem_;
}

void Reader::refuse_line(const std::uint32_t line, std::string text)
{
	const auto after = std::ranges::upper_bound(problems_, line, {}, &Problem::line);
	problems_.insert(after, Problem{line, std::move(text)});
}

} // namespace qos::config
