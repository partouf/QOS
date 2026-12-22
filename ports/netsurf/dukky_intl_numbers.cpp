/* NetSurf on QOS: Intl.NumberFormat's formatting (dukky_intl_numbers.h) */
#include "dukky_intl_numbers.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace intl::numbers::detail {

/* A number's decimal digits: digits, without leading or trailing zeros
 * (none for 0), and where the point goes in them (point_at digits are
 * before it; may be negative or beyond them) */
struct Decimal {
	std::string digits;
	int point_at;
};

/* The shortest decimal that reads back as magnitude (finite, not
 * negative): ICU rounds that one, not the double's exact binary value */
static Decimal shortest(const double magnitude)
{
	Decimal decimal{.digits = {}, .point_at = 0};
	if (magnitude == 0) {
		return decimal;
	}
	char text[64];
	for (int precision = 1; precision <= 17; precision++) {
		std::snprintf(text, sizeof text, "%.*e", precision - 1, magnitude);
		if (std::strtod(text, nullptr) == magnitude) {
			break;
		}
	}
	int exponent = 0;
	for (const char *c = text; *c != '\0'; c++) {
		if (*c >= '0' && *c <= '9') {
			decimal.digits.push_back(*c);
		} else if (*c == 'e') {
			exponent = std::atoi(c + 1);
			break;
		}
	}
	while (!decimal.digits.empty() && decimal.digits.back() == '0') {
		decimal.digits.pop_back();
	}
	decimal.point_at = exponent + 1;
	return decimal;
}

/* decimal rounded half away from zero to its first kept digits */
static Decimal rounded(Decimal decimal, const int kept)
{
	if (kept >= static_cast<int>(decimal.digits.size())) {
		return decimal;
	}
	if (kept < 0) {
		return {.digits = {}, .point_at = 0};
	}
	const bool is_up = decimal.digits[static_cast<std::size_t>(kept)] >= '5';
	decimal.digits.resize(static_cast<std::size_t>(kept));
	if (is_up) {
		std::size_t i = decimal.digits.size();
		while (i > 0 && decimal.digits[i - 1] == '9') {
			decimal.digits.pop_back();
			i--;
		}
		if (i == 0) {
			decimal.digits = "1";
			decimal.point_at++;
		} else {
			decimal.digits[i - 1]++;
		}
	}
	while (!decimal.digits.empty() && decimal.digits.back() == '0') {
		decimal.digits.pop_back();
	}
	if (decimal.digits.empty()) {
		decimal.point_at = 0;
	}
	return decimal;
}

static std::string grouped(const std::string &integer, const Grouping grouping)
{
	const std::size_t digits = integer.size();
	if (grouping == Grouping::NONE || digits < 4 || (grouping == Grouping::MIN2 && digits < 5)) {
		return integer;
	}
	std::string result;
	for (std::size_t i = 0; i < digits; i++) {
		if (i > 0 && (digits - i) % 3 == 0) {
			result.push_back(',');
		}
		result.push_back(integer[i]);
	}
	return result;
}

} // namespace intl::numbers::detail

std::string intl::numbers::format(const double number, const Options &options)
{
	const std::string suffix = options.style == Style::PERCENT ? "%" : "";
	if (std::isnan(number)) {
		/* (as ICU: a sign only with "always") */
		return (options.sign_display == SignDisplay::ALWAYS ? "+NaN" : "NaN") + suffix;
	}
	const bool is_negative = std::signbit(number);
	const double magnitude = std::fabs(number);
	std::string body;
	bool is_zero = false;
	if (std::isinf(magnitude)) {
		body = "∞";
	} else {
		detail::Decimal decimal = detail::shortest(magnitude);
		if (options.style == Style::PERCENT && !decimal.digits.empty()) {
			decimal.point_at += 2;
		}
		const bool is_significant = options.maximum_significant_digits > 0;
		decimal = detail::rounded(decimal,
			is_significant ? options.maximum_significant_digits : decimal.point_at + options.maximum_fraction_digits);
		is_zero = decimal.digits.empty();

		std::string integer;
		std::string fraction;
		for (int i = 0; i < static_cast<int>(decimal.digits.size()); i++) {
			(i < decimal.point_at ? integer : fraction).push_back(decimal.digits[static_cast<std::size_t>(i)]);
		}
		if (decimal.point_at > static_cast<int>(decimal.digits.size())) {
			integer.append(static_cast<std::size_t>(decimal.point_at) - decimal.digits.size(), '0');
		}
		if (decimal.point_at < 0 && !decimal.digits.empty()) {
			fraction.insert(0, static_cast<std::size_t>(-decimal.point_at), '0');
		}

		/* the fraction's least digits */
		std::size_t minimum_fraction = static_cast<std::size_t>(options.minimum_fraction_digits);
		if (is_significant) {
			const auto wanted = static_cast<std::size_t>(options.minimum_significant_digits);
			if (!integer.empty()) {
				minimum_fraction = wanted > integer.size() ? wanted - integer.size() : 0;
			} else if (!fraction.empty()) {
				/* 0.00ddd: the zeros after the point don't count */
				minimum_fraction = fraction.find_first_not_of('0') + wanted;
			} else {
				minimum_fraction = wanted > 1 ? wanted - 1 : 0;	/* 0: its 0 counts */
			}
		}
		while (fraction.size() < minimum_fraction) {
			fraction.push_back('0');
		}
		while (static_cast<int>(integer.size()) < options.minimum_integer_digits) {
			integer.insert(integer.begin(), '0');
		}
		body = detail::grouped(integer, options.grouping);
		if (!fraction.empty()) {
			body += "." + fraction;
		}
	}

	std::string sign;
	switch (options.sign_display) {
	case SignDisplay::AUTO:
		sign = is_negative ? "-" : "";
		break;
	case SignDisplay::NEVER:
		break;
	case SignDisplay::ALWAYS:
		sign = is_negative ? "-" : "+";
		break;
	case SignDisplay::EXCEPT_ZERO:
		sign = is_zero ? "" : is_negative ? "-" : "+";
		break;
	case SignDisplay::NEGATIVE:
		sign = is_negative && !is_zero ? "-" : "";
		break;
	}
	return sign + body + suffix;
}
