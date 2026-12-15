// Time: a monotonic clock and UTC (see qos/kernel/clock.h)
#include "qos/kernel/atomic64.h"
#include "qos/kernel/clock.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/divide.h"
#include "qos/kernel/pit.h"
#include "qos/kernel/rtc.h"
#include "qos/cpuid.h"
#include "qos/interrupts.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::clock::detail {

constexpr std::uint16_t CALIBRATION_PIT_COUNT = 0xFFFF;	// the longest countdown: about 55 ms
constexpr std::uint32_t PIT_WAIT_LIMIT = 100000000;	// polls, in case there is no PIT
constexpr std::int64_t NANOSECONDS_PER_TICK = NANOSECONDS_PER_SECOND / 100;	// apic::start_timer(100)
constexpr std::int64_t SECONDS_PER_DAY = 86400;

// Set once by init(), before the APs start; only read after that
Source clock_source = Source::NONE;
std::uint64_t tsc_at_start;
std::uint32_t ticks_at_start;
std::uint32_t measured_khz;
// TSC counts to nanoseconds: (counts * multiplier) >> shift, multiplier
// below 2^32 (shift as large as allows that, at most 32)
std::uint32_t multiplier;
std::uint32_t shift;
std::uint64_t utc_at_start;	// a std::int64_t: nanoseconds since 1970 when monotonic() was 0 (set_utc changes it: only atomically)
bool utc_from_rtc;
bool invariant_tsc;

std::uint64_t read_tsc()
{
	std::uint32_t low;
	std::uint32_t high;
	asm volatile("rdtsc" : "=a"(low), "=d"(high));
	return (std::uint64_t{high} << 32) | low;
}

// The TSC's rate in kHz, counted over the PIT's longest countdown; 0 if
// the PIT doesn't count down
std::uint32_t measure_tsc_khz()
{
	const interrupts::Off off;	// nothing in between
	pit::start_countdown(CALIBRATION_PIT_COUNT);
	const auto start = read_tsc();
	std::uint32_t polls = 0;
	while (!pit::countdown_done() && ++polls < PIT_WAIT_LIMIT) {
	}
	const auto counted = read_tsc() - start;
	if (polls == PIT_WAIT_LIMIT) {
		return 0;
	}
	// counted / (CALIBRATION_PIT_COUNT / FREQUENCY) / 1000
	return static_cast<std::uint32_t>(
		divide::u64_by_u32(counted * pit::FREQUENCY, std::uint32_t{CALIBRATION_PIT_COUNT} * 1000));
}

// multiplier and shift for khz: nanoseconds = counts * 10^6 / khz
void set_conversion(const std::uint32_t khz)
{
	constexpr std::uint64_t NANOSECONDS_PER_MILLISECOND = 1000000;
	shift = 32;
	while (shift > 0 && divide::u64_by_u32(NANOSECONDS_PER_MILLISECOND << shift, khz) > 0xFFFFFFFFull) {
		--shift;
	}
	multiplier = static_cast<std::uint32_t>(divide::u64_by_u32(NANOSECONDS_PER_MILLISECOND << shift, khz));
}

// (counts * multiplier) >> shift without a 96-bit type: the two halves of
// counts apart. Exact: the high half's product is a multiple of 2^32, so
// shifting it never drops a bit the low half's would carry into.
std::int64_t tsc_to_nanoseconds(const std::uint64_t counts)
{
	const std::uint64_t low = (counts & 0xFFFFFFFFull) * multiplier;
	const std::uint64_t high = (counts >> 32) * multiplier;
	return static_cast<std::int64_t>((high << (32 - shift)) + (low >> shift));
}

// Days since 1970-01-01 of a date in the Gregorian calendar (Howard
// Hinnant's days_from_civil, for years from 1970)
std::int64_t days_from_civil(std::uint32_t year, const std::uint32_t month, const std::uint32_t day)
{
	year -= month <= 2 ? 1 : 0;
	const std::uint32_t era = year / 400;
	const std::uint32_t year_of_era = year - era * 400;
	const std::uint32_t day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
	const std::uint32_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
	return std::int64_t{era} * 146097 + day_of_era - 719468;
}

// The date of a day since 1970-01-01 (civil_from_days)
void civil_from_days(const std::uint32_t days, std::uint32_t &year, std::uint32_t &month, std::uint32_t &day)
{
	const std::uint32_t shifted = days + 719468;
	const std::uint32_t era = shifted / 146097;
	const std::uint32_t day_of_era = shifted - era * 146097;
	const std::uint32_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
	const std::uint32_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
	const std::uint32_t month_part = (5 * day_of_year + 2) / 153;
	day = day_of_year - (153 * month_part + 2) / 5 + 1;
	month = month_part < 10 ? month_part + 3 : month_part - 9;
	year = year_of_era + era * 400 + (month <= 2 ? 1 : 0);
}

void print_decimal(const std::uint32_t value, const std::uint32_t digits)
{
	char text[10];
	std::uint32_t count = 0;
	std::uint32_t rest = value;
	do {
		text[count++] = static_cast<char>('0' + rest % 10);
		rest /= 10;
	} while (rest != 0 && count < sizeof(text));
	for (std::uint32_t pad = count; pad < digits; ++pad) {
		vga_putchar('0');
	}
	while (count > 0) {
		vga_putchar(text[--count]);
	}
}

} // namespace qos::clock::detail

using namespace qos::clock::detail;

namespace qos::clock {

QOS_CALL void init()
{
	const auto cpu = cpuid::detect();
	invariant_tsc = cpu.has_power_edx(cpuid::POWER_EDX_INVARIANT_TSC);
	if (cpu.has_edx(cpuid::EDX_TSC)) {
		measured_khz = measure_tsc_khz();
	}
	if (measured_khz != 0) {
		set_conversion(measured_khz);
	}

	rtc::DateTime now{};
	utc_from_rtc = rtc::read(now);
	if (utc_from_rtc) {
		const auto days = days_from_civil(now.year, now.month, now.day);
		const auto seconds = days * SECONDS_PER_DAY + now.hour * 3600 + now.minute * 60 + now.second;
		utc_at_start = seconds * NANOSECONDS_PER_SECOND;
	}
	// right after reading the RTC: monotonic() starts at that second
	tsc_at_start = measured_khz != 0 ? read_tsc() : 0;
	ticks_at_start = apic::ticks();
	clock_source = measured_khz != 0 ? Source::TSC : Source::TICKS;

	vga_print("time: "sv);
	if (utc_from_rtc) {
		print_utc(static_cast<std::int64_t>(utc_at_start));
		vga_print(now.century_from_acpi ? " (RTC)"sv : " (RTC, century 20 assumed)"sv);
	} else {
		vga_print("no RTC, starts at 1970"sv);
	}
	if (clock_source == Source::TSC) {
		vga_print(", TSC "sv);
		print_decimal(measured_khz / 1000, 1);
		vga_putchar('.');
		print_decimal(measured_khz % 1000, 3);
		vga_print(" MHz"sv);
		vga_print(invariant_tsc ? " (invariant)"sv : " (not invariant)"sv);
	} else {
		vga_print(", no TSC: 10 ms ticks"sv);
	}
	vga_putchar('\n');
}

QOS_CALL std::int64_t monotonic()
{
	switch (clock_source) {
	case Source::TSC:
		return tsc_to_nanoseconds(read_tsc() - tsc_at_start);
	case Source::TICKS:
		return std::int64_t{apic::ticks() - ticks_at_start} * NANOSECONDS_PER_TICK;
	case Source::NONE:
		break;
	}
	return 0;
}

QOS_CALL std::int64_t utc()
{
	return static_cast<std::int64_t>(atomic64::load(utc_at_start)) + monotonic();
}

QOS_CALL bool set_utc(const std::int64_t utc_time)
{
	if (utc_time < 0) {
		return false;
	}
	atomic64::store(utc_at_start, static_cast<std::uint64_t>(utc_time - monotonic()));
	utc_from_rtc = true;
	std::uint32_t nanoseconds;
	const auto seconds = divide::u64_by_u32(static_cast<std::uint64_t>(utc_time), NANOSECONDS_PER_SECOND, nanoseconds);
	std::uint32_t second_of_day;
	const auto days = static_cast<std::uint32_t>(divide::u64_by_u32(seconds, SECONDS_PER_DAY, second_of_day));
	rtc::DateTime time{};
	civil_from_days(days, time.year, time.month, time.day);
	time.hour = second_of_day / 3600;
	time.minute = second_of_day / 60 % 60;
	time.second = second_of_day % 60;
	return rtc::write(time);
}

QOS_CALL Source source()
{
	return clock_source;
}

QOS_CALL std::uint32_t tsc_khz()
{
	return measured_khz;
}

QOS_CALL bool has_utc()
{
	return utc_from_rtc;
}

QOS_CALL void print_utc(const std::int64_t utc_time)
{
	const auto since_1970 = static_cast<std::uint64_t>(utc_time < 0 ? 0 : utc_time);
	std::uint32_t nanoseconds;
	const auto seconds = divide::u64_by_u32(since_1970, NANOSECONDS_PER_SECOND, nanoseconds);
	std::uint32_t second_of_day;
	const auto days = static_cast<std::uint32_t>(divide::u64_by_u32(seconds, SECONDS_PER_DAY, second_of_day));
	std::uint32_t year, month, day;
	civil_from_days(days, year, month, day);
	print_decimal(year, 4);
	vga_putchar('-');
	print_decimal(month, 2);
	vga_putchar('-');
	print_decimal(day, 2);
	vga_putchar(' ');
	print_decimal(second_of_day / 3600, 2);
	vga_putchar(':');
	print_decimal(second_of_day / 60 % 60, 2);
	vga_putchar(':');
	print_decimal(second_of_day % 60, 2);
	vga_putchar('.');
	print_decimal(nanoseconds / 1000000, 3);
	vga_print(" UTC"sv);
}

} // namespace qos::clock
