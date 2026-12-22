/* NetSurf on QOS: Intl.Collator's comparison (dukky_intl_collation.h) */
#include "dukky_intl_collation.h"
#include "dukky_intl_unicode.h"

#include <algorithm>
#include <iterator>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace intl::collation::detail {

/* The root collation's order (DUCET) of the punctuation and symbols of
 * ASCII and Latin-1 that sort before digits; others follow them, by code
 * point */
constexpr char32_t PUNCTUATION_ORDER[] = U"_-,;:!?.·'\"()[]{}§@*/\\&#%`^+<=>|~$€";

/* DUCET's order of the accents of Latin letters; others follow them, by
 * code point */
constexpr char32_t ACCENT_ORDER[] = {0x301, 0x300, 0x306, 0x302, 0x30C, 0x30A, 0x308, 0x30B, 0x303, 0x307, 0x327,
	0x328, 0x304};

constexpr char32_t AFTER_ORDERED = 0x1000;

/* A punctuation mark's or symbol's place: its rank, if ranked */
static char32_t punctuation_weight(const char32_t code)
{
	for (std::size_t i = 0; PUNCTUATION_ORDER[i] != 0; i++) {
		if (PUNCTUATION_ORDER[i] == code) {
			return static_cast<char32_t>(i);
		}
	}
	return AFTER_ORDERED + code;
}

static char32_t accent_weight(const char32_t accent)
{
	if (accent == 0) {
		return 0;
	}
	for (std::size_t i = 0; i < std::size(ACCENT_ORDER); i++) {
		if (ACCENT_ORDER[i] == accent) {
			return static_cast<char32_t>(i + 1);
		}
	}
	return AFTER_ORDERED + accent;
}

/* A collation element: what one code point (or a run of digits, with
 * numeric) weighs */
struct Element {
	unicode::Group group;
	char32_t primary;	/* the base letter, digit value or code point */
	std::u32string number;	/* numeric: the digits without leading zeros */
	char32_t accent;	/* its weight (accent_weight), 0: none */
	bool is_upper;
	char32_t code_point;	/* for the last resort of VARIANT */
};

static std::vector<Element> elements_of(const std::span<const char32_t> text, const Options &options)
{
	std::vector<Element> elements;
	for (std::size_t i = 0; i < text.size(); i++) {
		const char32_t code = text[i];
		const unicode::Group group = unicode::group_of(code);
		if (group == unicode::Group::IGNORABLE) {
			continue;
		}
		if (options.ignores_punctuation &&
			(group == unicode::Group::SPACE || group == unicode::Group::PUNCTUATION)) {
			continue;
		}
		if (group == unicode::Group::ACCENT) {
			/* a combining mark: an accent of what it follows */
			if (!elements.empty() && elements.back().accent == 0) {
				elements.back().accent = accent_weight(code);
			}
			continue;
		}
		Element element{.group = group, .primary = code, .number = {}, .accent = 0, .is_upper = false,
			.code_point = code};
		if (group == unicode::Group::PUNCTUATION || group == unicode::Group::SYMBOL) {
			element.primary = punctuation_weight(code);
			if (element.primary < AFTER_ORDERED) {
				element.group = unicode::Group::PUNCTUATION;
			}
		}
		if (group == unicode::Group::DIGIT && options.is_numeric) {
			while (i < text.size() && unicode::digit_value(text[i]) >= 0) {
				const auto digit = static_cast<char32_t>(U'0' + unicode::digit_value(text[i]));
				if (!(element.number.empty() && digit == U'0')) {
					element.number.push_back(digit);
				}
				i++;
			}
			i--;
			if (element.number.empty()) {
				element.number.push_back(U'0');
			}
			element.code_point = 0;	/* leading zeros don't count at all */
		} else if (group == unicode::Group::DIGIT) {
			element.primary = static_cast<char32_t>(unicode::digit_value(code));
		} else if (group == unicode::Group::LETTER) {
			const unicode::Letter letter = unicode::letter_of(code);
			element.primary = letter.base;
			element.accent = accent_weight(letter.accent);
			element.is_upper = letter.is_upper;
		}
		elements.push_back(std::move(element));
	}
	return elements;
}

static int sign(const auto difference)
{
	return difference < 0 ? -1 : difference > 0 ? 1 : 0;
}

static int compare_primary(const Element &a, const Element &b)
{
	if (a.group != b.group) {
		return a.group < b.group ? -1 : 1;
	}
	if (!a.number.empty() || !b.number.empty()) {
		if (a.number.size() != b.number.size()) {
			return a.number.size() < b.number.size() ? -1 : 1;
		}
		return sign(a.number.compare(b.number));
	}
	return a.primary < b.primary ? -1 : a.primary > b.primary ? 1 : 0;
}

static int compare_accent(const Element &a, const Element &b)
{
	return a.accent < b.accent ? -1 : a.accent > b.accent ? 1 : 0;
}

/* Lower case first, unless upper case first */
static int compare_case(const Element &a, const Element &b, const CaseFirst case_first)
{
	if (a.is_upper == b.is_upper) {
		return 0;
	}
	const bool is_a_first = case_first == CaseFirst::UPPER ? a.is_upper : !a.is_upper;
	return is_a_first ? -1 : 1;
}

/* One level: element by element, then the shorter first */
static int compare_level(const std::vector<Element> &a, const std::vector<Element> &b, const auto &compare_elements)
{
	const std::size_t common = std::min(a.size(), b.size());
	for (std::size_t i = 0; i < common; i++) {
		if (const int result = compare_elements(a[i], b[i]); result != 0) {
			return result;
		}
	}
	return a.size() < b.size() ? -1 : a.size() > b.size() ? 1 : 0;
}

} // namespace intl::collation::detail

int intl::collation::compare(const std::span<const char32_t> a, const std::span<const char32_t> b,
	const Options &options)
{
	const std::vector<detail::Element> left = detail::elements_of(a, options);
	const std::vector<detail::Element> right = detail::elements_of(b, options);
	if (const int result = detail::compare_level(left, right, detail::compare_primary); result != 0) {
		return result;
	}
	if (options.sensitivity == Sensitivity::ACCENT || options.sensitivity == Sensitivity::VARIANT) {
		if (const int result = detail::compare_level(left, right, detail::compare_accent); result != 0) {
			return result;
		}
	}
	if (options.sensitivity == Sensitivity::CASE || options.sensitivity == Sensitivity::VARIANT) {
		const auto compare_case = [&options](const detail::Element &x, const detail::Element &y) {
			return detail::compare_case(x, y, options.case_first);
		};
		if (const int result = detail::compare_level(left, right, compare_case); result != 0) {
			return result;
		}
	}
	if (options.sensitivity == Sensitivity::VARIANT) {
		/* what the levels don't tell apart: by code point */
		return detail::compare_level(left, right, [](const detail::Element &x, const detail::Element &y) {
			return x.code_point < y.code_point ? -1 : x.code_point > y.code_point ? 1 : 0;
		});
	}
	return 0;
}
