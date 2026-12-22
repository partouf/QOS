/* NetSurf on QOS: Intl.DateTimeFormat's formatting (dukky_intl_dates.h) */
#include "dukky_intl_dates.h"

#include <cmath>
#include <cstdint>
#include <string>

namespace intl::dates::detail {

static const char *const MONTHS[] = {"January", "February", "March", "April", "May", "June", "July", "August",
	"September", "October", "November", "December"};
static const char *const WEEKDAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

struct Fields {
	std::int64_t year;
	int month;	/* 1-12 */
	int day;
	int weekday;	/* 0: Sunday */
	int hour;
	int minute;
	int second;
};

/* The civil date of days since 1970-01-01 (proleptic Gregorian) */
static Fields fields_of(const double time)
{
	const auto milliseconds = static_cast<std::int64_t>(std::floor(time));
	std::int64_t days = milliseconds / 86400000;
	std::int64_t in_day = milliseconds % 86400000;
	if (in_day < 0) {
		in_day += 86400000;
		days--;
	}
	Fields fields{};
	fields.weekday = static_cast<int>(((days % 7) + 11) % 7);	/* 1970-01-01 was a Thursday */
	const std::int64_t shifted = days + 719468;
	const std::int64_t era = (shifted >= 0 ? shifted : shifted - 146096) / 146097;
	const std::int64_t day_of_era = shifted - era * 146097;
	const std::int64_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
	const std::int64_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
	const std::int64_t month_index = (5 * day_of_year + 2) / 153;
	fields.day = static_cast<int>(day_of_year - (153 * month_index + 2) / 5 + 1);
	fields.month = static_cast<int>(month_index < 10 ? month_index + 3 : month_index - 9);
	fields.year = year_of_era + era * 400 + (fields.month <= 2 ? 1 : 0);
	fields.hour = static_cast<int>(in_day / 3600000);
	fields.minute = static_cast<int>(in_day / 60000 % 60);
	fields.second = static_cast<int>(in_day / 1000 % 60);
	return fields;
}

static std::string number(const std::int64_t value, const Width width)
{
	std::string text = std::to_string(value < 0 ? -value : value);
	if (width == Width::TWO_DIGIT) {
		if (text.size() < 2) {
			text.insert(text.begin(), '0');
		}
		text = text.substr(text.size() - 2);
	}
	return (value < 0 ? "-" : "") + text;
}

static std::string name(const char *const full, const Width width)
{
	const std::string text = full;
	if (width == Width::NARROW) {
		return text.substr(0, 1);
	}
	if (width == Width::SHORT) {
		return text.substr(0, 3);
	}
	return text;
}

/* "Sep" is short for September, as CLDR's en has it */
static std::string month_name(const int month, const Width width)
{
	return name(MONTHS[month - 1], width);
}

static std::string date_part(const Fields &fields, const Options &options)
{
	std::string text;
	const bool is_text_month = options.month == Width::NARROW || options.month == Width::SHORT ||
		options.month == Width::LONG;
	if (options.weekday != Width::NONE) {
		text = name(WEEKDAYS[fields.weekday], options.weekday);
		if (options.year != Width::NONE || options.month != Width::NONE || options.day != Width::NONE) {
			text += ", ";
		}
	}
	if (is_text_month) {
		/* "December 22, 2026", "December 2026", "December 22" */
		text += month_name(fields.month, options.month);
		if (options.day != Width::NONE) {
			text += " " + number(fields.day, options.day);
		}
		if (options.year != Width::NONE) {
			text += std::string(options.day != Width::NONE ? ", " : " ") + number(fields.year, options.year);
		}
		return text;
	}
	/* numeric: "12/22/2026", in that order, of what is shown */
	std::string numbers;
	const auto add = [&numbers](const std::string &part) {
		numbers += (numbers.empty() ? "" : "/") + part;
	};
	if (options.month != Width::NONE) {
		add(number(fields.month, options.month));
	}
	if (options.day != Width::NONE) {
		add(number(fields.day, options.day));
	}
	if (options.year != Width::NONE) {
		add(number(fields.year, options.year));
	}
	return text + numbers;
}

static std::string time_part(const Fields &fields, const Options &options)
{
	if (options.hour == Width::NONE) {
		/* minutes and seconds alone: "04:05" */
		std::string text;
		if (options.minute != Width::NONE) {
			text = number(fields.minute, options.second != Width::NONE ? Width::TWO_DIGIT : options.minute);
		}
		if (options.second != Width::NONE) {
			text += (text.empty() ? "" : ":") + number(fields.second, text.empty() ? options.second : Width::TWO_DIGIT);
		}
		return text;
	}
	std::string text;
	if (options.is_hour12) {
		const int hour = fields.hour % 12 == 0 ? 12 : fields.hour % 12;
		text = number(hour, options.hour);
	} else {
		text = number(fields.hour, Width::TWO_DIGIT);
	}
	if (options.minute != Width::NONE) {
		text += ":" + number(fields.minute, Width::TWO_DIGIT);
	}
	if (options.second != Width::NONE) {
		text += ":" + number(fields.second, Width::TWO_DIGIT);
	}
	if (options.is_hour12) {
		text += fields.hour < 12 ? " AM" : " PM";
	}
	return text;
}

static std::string date_style(const Fields &fields, const Style style)
{
	Options options;
	switch (style) {
	case Style::FULL:
		options.weekday = Width::LONG;
		[[fallthrough]];
	case Style::LONG:
		options.month = Width::LONG;
		options.day = Width::NUMERIC;
		options.year = Width::NUMERIC;
		break;
	case Style::MEDIUM:
		options.month = Width::SHORT;
		options.day = Width::NUMERIC;
		options.year = Width::NUMERIC;
		break;
	case Style::SHORT:
		options.month = Width::NUMERIC;
		options.day = Width::NUMERIC;
		options.year = Width::TWO_DIGIT;
		break;
	case Style::NONE:
		return "";
	}
	return date_part(fields, options);
}

static std::string time_style(const Fields &fields, const Style style, const bool is_hour12)
{
	Options options;
	options.is_hour12 = is_hour12;
	options.hour = Width::NUMERIC;
	options.minute = Width::TWO_DIGIT;
	if (style != Style::SHORT) {
		options.second = Width::TWO_DIGIT;
	}
	std::string text = time_part(fields, options);
	if (style == Style::FULL) {
		text += " Coordinated Universal Time";
	} else if (style == Style::LONG) {
		text += " UTC";
	}
	return text;
}

} // namespace intl::dates::detail

intl::dates::Options intl::dates::with_defaults(Options options)
{
	const bool has_component = options.weekday != Width::NONE || options.year != Width::NONE ||
		options.month != Width::NONE || options.day != Width::NONE || options.hour != Width::NONE ||
		options.minute != Width::NONE || options.second != Width::NONE;
	if (!has_component && options.date_style == Style::NONE && options.time_style == Style::NONE) {
		options.year = Width::NUMERIC;
		options.month = Width::NUMERIC;
		options.day = Width::NUMERIC;
	}
	return options;
}

std::string intl::dates::format(const double time, const Options &options)
{
	const detail::Fields fields = detail::fields_of(time);
	if (options.date_style != Style::NONE || options.time_style != Style::NONE) {
		const std::string date = detail::date_style(fields, options.date_style);
		const std::string clock = options.time_style == Style::NONE ? ""
			: detail::time_style(fields, options.time_style, options.is_hour12);
		if (date.empty() || clock.empty()) {
			return date + clock;
		}
		const bool is_long = options.date_style == Style::FULL || options.date_style == Style::LONG;
		return date + (is_long ? " at " : ", ") + clock;
	}
	const std::string date = detail::date_part(fields, options);
	const std::string clock = detail::time_part(fields, options);
	if (date.empty() || clock.empty()) {
		return date + clock;
	}
	return date + ", " + clock;
}
