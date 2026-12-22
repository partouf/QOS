// Host test of dukky_intl_numbers.cpp, dukky_intl_dates.cpp and
// dukky_intl_collation.cpp against ICU's results (make_intl_cases.js):
//   node make_intl_cases.js > intl_cases.txt
//   g++ -std=c++26 -I.. intl_format_test.cpp ../dukky_intl_numbers.cpp
//       ../dukky_intl_dates.cpp ../dukky_intl_collation.cpp
//       ../dukky_intl_graphemes.cpp ../dukky_intl_unicode.cpp
//   ./a.out intl_cases.txt
#include "dukky_intl_collation.h"
#include "dukky_intl_dates.h"
#include "dukky_intl_numbers.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::vector<std::string> split(const std::string &line)
{
	std::vector<std::string> fields;
	std::stringstream stream(line);
	std::string field;
	while (std::getline(stream, field, '\t')) {
		fields.push_back(field);
	}
	return fields;
}

std::u32string code_points(const std::string &field)
{
	std::u32string text;
	if (field == "-") {
		return text;
	}
	std::stringstream stream(field);
	std::string part;
	while (std::getline(stream, part, '.')) {
		text.push_back(static_cast<char32_t>(std::stoul(part, nullptr, 16)));
	}
	return text;
}

intl::dates::Width width(const std::string &name)
{
	static const std::map<std::string, intl::dates::Width> widths = {{"none", intl::dates::Width::NONE},
		{"numeric", intl::dates::Width::NUMERIC}, {"2-digit", intl::dates::Width::TWO_DIGIT},
		{"narrow", intl::dates::Width::NARROW}, {"short", intl::dates::Width::SHORT}, {"long", intl::dates::Width::LONG}};
	return widths.at(name);
}

intl::dates::Style style(const std::string &name)
{
	static const std::map<std::string, intl::dates::Style> styles = {{"none", intl::dates::Style::NONE},
		{"full", intl::dates::Style::FULL}, {"long", intl::dates::Style::LONG}, {"medium", intl::dates::Style::MEDIUM},
		{"short", intl::dates::Style::SHORT}};
	return styles.at(name);
}

std::string utf8(const std::u32string &text)
{
	std::string result;
	for (const char32_t c : text) {
		if (c < 0x80) {
			result.push_back(static_cast<char>(c));
		} else if (c < 0x800) {
			result.push_back(static_cast<char>(0xC0 | c >> 6));
			result.push_back(static_cast<char>(0x80 | (c & 0x3F)));
		} else if (c < 0x10000) {
			result.push_back(static_cast<char>(0xE0 | c >> 12));
			result.push_back(static_cast<char>(0x80 | (c >> 6 & 0x3F)));
			result.push_back(static_cast<char>(0x80 | (c & 0x3F)));
		} else {
			result.push_back(static_cast<char>(0xF0 | c >> 18));
			result.push_back(static_cast<char>(0x80 | (c >> 12 & 0x3F)));
			result.push_back(static_cast<char>(0x80 | (c >> 6 & 0x3F)));
			result.push_back(static_cast<char>(0x80 | (c & 0x3F)));
		}
	}
	return result;
}

} // namespace

int main(int argc, char **argv)
{
	std::ifstream file(argc > 1 ? argv[1] : "intl_cases.txt");
	std::map<char, int> cases;
	std::map<char, int> failures;
	std::string line;
	while (std::getline(file, line)) {
		const std::vector<std::string> f = split(line);
		if (f.empty()) {
			continue;
		}
		const char kind = f[0][0];
		std::string got;
		std::string expected;
		if (kind == 'N') {
			intl::numbers::Options options;
			options.style = f[1] == "percent" ? intl::numbers::Style::PERCENT : intl::numbers::Style::DECIMAL;
			options.grouping = f[2] == "none" ? intl::numbers::Grouping::NONE
				: f[2] == "min2" ? intl::numbers::Grouping::MIN2 : intl::numbers::Grouping::ALWAYS;
			options.sign_display = f[3] == "always" ? intl::numbers::SignDisplay::ALWAYS
				: f[3] == "never" ? intl::numbers::SignDisplay::NEVER
				: f[3] == "exceptZero" ? intl::numbers::SignDisplay::EXCEPT_ZERO
				: f[3] == "negative" ? intl::numbers::SignDisplay::NEGATIVE : intl::numbers::SignDisplay::AUTO;
			options.minimum_integer_digits = std::stoi(f[4]);
			options.minimum_fraction_digits = std::stoi(f[5]);
			options.maximum_fraction_digits = std::stoi(f[6]);
			options.minimum_significant_digits = std::stoi(f[7]);
			options.maximum_significant_digits = std::stoi(f[8]);
			got = intl::numbers::format(std::strtod(f[9].c_str(), nullptr), options);
			expected = f[10];
		} else if (kind == 'D') {
			intl::dates::Options options;
			options.weekday = width(f[1]);
			options.year = width(f[2]);
			options.month = width(f[3]);
			options.day = width(f[4]);
			options.hour = width(f[5]);
			options.minute = width(f[6]);
			options.second = width(f[7]);
			options.is_hour12 = f[8] == "true";
			options.date_style = style(f[9]);
			options.time_style = style(f[10]);
			got = intl::dates::format(std::strtod(f[11].c_str(), nullptr), intl::dates::with_defaults(options));
			expected = f[12];
		} else if (kind == 'C') {
			intl::collation::Options options;
			options.sensitivity = f[1] == "base" ? intl::collation::Sensitivity::BASE
				: f[1] == "accent" ? intl::collation::Sensitivity::ACCENT
				: f[1] == "case" ? intl::collation::Sensitivity::CASE : intl::collation::Sensitivity::VARIANT;
			options.case_first = f[2] == "upper" ? intl::collation::CaseFirst::UPPER
				: f[2] == "lower" ? intl::collation::CaseFirst::LOWER : intl::collation::CaseFirst::NONE;
			options.is_numeric = f[3] == "true";
			options.ignores_punctuation = f[4] == "true";
			const std::u32string a = code_points(f[5]);
			const std::u32string b = code_points(f[6]);
			const int result = intl::collation::compare(a, b, options);
			got = std::to_string(result < 0 ? -1 : result > 0 ? 1 : 0);
			expected = f[7];
			if (got != expected) {
				got = "\"" + utf8(a) + "\" vs \"" + utf8(b) + "\": " + got;
				expected = f[1] + "/" + f[2] + "/" + f[3] + ": " + expected;
			}
		} else {
			continue;
		}
		cases[kind]++;
		if (got != expected) {
			if (++failures[kind] <= (std::getenv("ALL") ? 100000 : 12)) {
				std::printf("%c FAIL: got [%s] expected [%s]   (%s)\n", kind, got.c_str(), expected.c_str(),
					kind == 'C' ? "" : line.c_str());
			}
		}
	}
	int total_failures = 0;
	for (const auto &[kind, count] : cases) {
		std::printf("%c: %d cases, %d failed\n", kind, count, failures[kind]);
		total_failures += failures[kind];
	}
	return total_failures == 0 ? 0 : 1;
}
