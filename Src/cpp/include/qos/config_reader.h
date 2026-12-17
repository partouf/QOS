#pragma once

// Reads the text of a config file (Src/cpp/config/config_reader.cpp), for
// QOS's own files in etc/: an entry a line, words with spaces or tabs
// between them, usually a name first; '#' starts a comment to the end of
// the line; blank lines are fine. What the words mean is the caller's. Pure:
// only standard headers (host-tested, tools/tests); loading the file and
// saying what is wrong with it: qos/config_file.h.
//
//   qos::config::Reader file{text};
//   while (file.next_line()) {
//       const auto name = file.word();
//       if (name == "vsync"sv) {
//           const auto is_on = file.on_or_off();
//           if (file.is_line_good()) {
//               settings.is_vsync_on = is_on;
//           }
//       } else {
//           file.refuse("no such setting");
//       }
//   }
//   file.problems()	// each with its line
//
// What is asked of a line that has something else notes that as the line's
// problem (its first one counts) and gives a default value, so ask for all
// of it and then whether the line was good.

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace qos::config {

struct Problem {
	std::uint32_t line;	// from 1
	std::string text;	// "vsync: 'of' is none of: on off"

	friend bool operator==(const Problem &, const Problem &) = default;
};

// A word and what it means
template <typename Meaning>
struct Named {
	std::string_view name;
	Meaning meaning;
};

template <typename Meaning>
std::optional<Meaning> meaning_of(const std::string_view word, const std::span<const Named<Meaning>> names)
{
	for (const auto &named : names) {
		if (named.name == word) {
			return named.meaning;
		}
	}
	return std::nullopt;
}

// A whole number, with or without a sign; nothing if word is anything else
std::optional<std::int64_t> number_in(std::string_view word);

class Reader {
public:
	explicit Reader(const std::string_view text) : rest_{text} {}

	// The next line with words on it; false at the end
	bool next_line();
	std::uint32_t line() const { return line_; }

	// The line's next word (part of the text); empty after the last
	std::string_view word();

	// The next word as a number from lowest to highest
	template <typename Number>
	Number number(const Number lowest, const Number highest)
	{
		static_assert(sizeof(Number) <= sizeof(std::uint32_t));
		return static_cast<Number>(number_within(lowest, highest));
	}

	// The next word as one of names: what it means
	template <typename Meaning>
	Meaning one_of(const std::span<const Named<Meaning>> names)
	{
		const auto given = word();
		if (const auto meaning = meaning_of(given, names)) {
			return *meaning;
		}
		std::string known;
		for (const auto &named : names) {
			known += ' ';
			known += named.name;
		}
		refuse_word(given, known);
		return Meaning{};
	}
	template <typename Meaning>
	Meaning one_of(const std::initializer_list<Named<Meaning>> names)
	{
		return one_of(std::span<const Named<Meaning>>{names.begin(), names.size()});
	}

	bool on_or_off();

	// Something else is wrong with this line: "NAME: why", with its first word
	void refuse(std::string_view why);

	// Whether nothing was wrong with it; words that are left are
	[[nodiscard]] bool is_line_good();

	// Of an earlier line, found out later
	void refuse_line(std::uint32_t line, std::string text);

	// In the order of the lines
	std::span<const Problem> problems() const { return problems_; }

private:
	std::int64_t number_within(std::int64_t lowest, std::int64_t highest);
	void refuse_word(std::string_view word, std::string_view known);

	std::string_view rest_;		// after this line
	std::string_view words_;	// of this line, not taken yet
	std::string_view name_;		// its first word
	std::uint32_t line_ = 0;
	bool has_problem_ = false;
	std::vector<Problem> problems_;
};

} // namespace qos::config
