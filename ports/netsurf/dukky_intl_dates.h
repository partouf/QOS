/* NetSurf on QOS: Intl.DateTimeFormat's formatting (dukky_intl.cpp), for
 * en-US and the time zone UTC (QOS has no others): CLDR's en patterns,
 * "12/22/2026", "Dec 22, 2026", "3:04:05 PM" and the like */
#pragma once

#include <cstdint>
#include <string>

namespace intl::dates {

/* How a component is shown (NONE: not at all) */
enum class Width : std::uint8_t {
	NONE,
	NUMERIC,
	TWO_DIGIT,
	NARROW,
	SHORT,
	LONG,
};

enum class Style : std::uint8_t {
	NONE,
	FULL,
	LONG,
	MEDIUM,
	SHORT,
};

struct Options {
	Width weekday = Width::NONE;
	Width year = Width::NONE;
	Width month = Width::NONE;
	Width day = Width::NONE;
	Width hour = Width::NONE;
	Width minute = Width::NONE;
	Width second = Width::NONE;
	bool is_hour12 = true;
	Style date_style = Style::NONE;
	Style time_style = Style::NONE;
};

/* The options with the components a format without any shows (the
 * date's numeric year, month and day) */
Options with_defaults(Options options);

/* time: milliseconds since 1970 (a valid time value) */
std::string format(double time, const Options &options);

} // namespace intl::dates
