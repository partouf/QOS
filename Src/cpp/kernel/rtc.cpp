// The real-time clock in the CMOS (see qos/kernel/rtc.h)
#include "qos/kernel/rtc.h"
#include "qos/kernel/acpi.h"
#include "qos/interrupts.h"
#include "qos/io.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::rtc::detail {

constexpr std::uint16_t CMOS_INDEX = 0x70;
constexpr std::uint16_t CMOS_DATA = 0x71;

constexpr std::uint8_t SECONDS = 0x00;
constexpr std::uint8_t MINUTES = 0x02;
constexpr std::uint8_t HOURS = 0x04;
constexpr std::uint8_t WEEKDAY = 0x06;	// 1 (Sunday) .. 7
constexpr std::uint8_t DAY = 0x07;
constexpr std::uint8_t MONTH = 0x08;
constexpr std::uint8_t YEAR = 0x09;		// 0..99
constexpr std::uint8_t STATUS_A = 0x0A;
constexpr std::uint8_t STATUS_B = 0x0B;

constexpr std::uint8_t A_UPDATE_IN_PROGRESS = 1u << 7;	// the registers are about to change (or are changing)
constexpr std::uint8_t B_24_HOUR = 1u << 1;
constexpr std::uint8_t B_SET = 1u << 7;		// updates halted while the registers are written
constexpr std::uint8_t B_BINARY = 1u << 2;		// else BCD
constexpr std::uint8_t HOUR_PM = 1u << 7;		// in 12-hour mode

constexpr std::uint32_t FADT_CENTURY = 108;	// the FADT's byte: CMOS index of the century, 0 if none
constexpr std::uint32_t WAIT_LIMIT = 1000000;	// polls of the update flag (an update takes under 2 ms)
constexpr std::uint32_t READ_ATTEMPTS = 10;

std::uint8_t read_register(const std::uint8_t index)
{
	const interrupts::Off off;	// index and data belong together
	outb(CMOS_INDEX, index);	// bit 7 clear: NMIs stay enabled
	return inb(CMOS_DATA);
}

void write_register(const std::uint8_t index, const std::uint8_t value)
{
	const interrupts::Off off;	// index and data belong together
	outb(CMOS_INDEX, index);
	outb(CMOS_DATA, value);
}

std::uint32_t from_bcd(const std::uint8_t value)
{
	return (value >> 4) * 10 + (value & 0x0F);
}

std::uint8_t to_bcd(const std::uint32_t value)
{
	return static_cast<std::uint8_t>(value / 10 << 4 | value % 10);
}

// 1 (Sunday) .. 7 of a date (Zeller's congruence, Gregorian)
std::uint8_t weekday_of(const DateTime &time)
{
	std::uint32_t month = time.month;
	std::uint32_t year = time.year;
	if (month < 3) {
		month += 12;
		--year;
	}
	const std::uint32_t saturday_first = (time.day + 13 * (month + 1) / 5 + year + year / 4 - year / 100 + year / 400) % 7;
	return static_cast<std::uint8_t>((saturday_first + 6) % 7 + 1);
}

// The registers as they are, undecoded
struct Raw {
	std::uint8_t second, minute, hour, day, month, year, century;

	bool operator==(const Raw &) const = default;
};

bool wait_until_not_updating()
{
	for (std::uint32_t polls = 0; polls < WAIT_LIMIT; ++polls) {
		if ((read_register(STATUS_A) & A_UPDATE_IN_PROGRESS) == 0) {
			return true;
		}
	}
	return false;
}

Raw read_raw(const std::uint8_t century_index)
{
	return Raw{read_register(SECONDS), read_register(MINUTES), read_register(HOURS), read_register(DAY),
		read_register(MONTH), read_register(YEAR), century_index != 0 ? read_register(century_index) : std::uint8_t{0}};
}

// The CMOS index of the century register, from the FADT; 0 if there is none
std::uint8_t century_index()
{
	const auto fadt = acpi::find("FACP"sv);
	std::uint8_t index = 0;
	if (fadt == ::acpi::NONE || acpi::read(fadt, FADT_CENTURY, &index, 1) != 1) {
		return 0;
	}
	return index;
}

bool is_valid(const DateTime &time)
{
	return time.month >= 1 && time.month <= 12 && time.day >= 1 && time.day <= 31 && time.hour < 24
		&& time.minute < 60 && time.second < 60 && time.year >= 1970;
}

} // namespace qos::rtc::detail

using namespace qos::rtc::detail;

namespace qos::rtc {

QOS_CALL bool read(DateTime &time)
{
	const auto century = century_index();
	// Two reads in a row that agree: no update came in between
	Raw raw{};
	bool settled = false;
	for (std::uint32_t attempt = 0; attempt < READ_ATTEMPTS && !settled; ++attempt) {
		if (!wait_until_not_updating()) {
			return false;
		}
		const auto first = read_raw(century);
		if (!wait_until_not_updating()) {
			return false;
		}
		raw = read_raw(century);
		settled = raw == first;
	}
	if (!settled) {
		return false;
	}

	const auto status_b = read_register(STATUS_B);
	const bool is_bcd = (status_b & B_BINARY) == 0;
	const auto decode = [is_bcd](const std::uint8_t value) {
		return is_bcd ? from_bcd(value) : std::uint32_t{value};
	};
	time.second = decode(raw.second);
	time.minute = decode(raw.minute);
	time.day = decode(raw.day);
	time.month = decode(raw.month);
	time.hour = decode(raw.hour & static_cast<std::uint8_t>(~HOUR_PM));
	if ((status_b & B_24_HOUR) == 0) {	// 12-hour: 12 AM is 0, 12 PM is 12
		time.hour = time.hour % 12 + ((raw.hour & HOUR_PM) != 0 ? 12 : 0);
	}
	time.century_from_acpi = century != 0;
	time.year = (century != 0 ? decode(raw.century) : 20) * 100 + decode(raw.year);
	return is_valid(time);
}

QOS_CALL bool write(const DateTime &time)
{
	const auto century = century_index();
	if (!is_valid(time) || (century == 0 && (time.year < 2000 || time.year > 2099))) {
		return false;
	}
	const auto status_b = read_register(STATUS_B);
	const bool is_bcd = (status_b & B_BINARY) == 0;
	const auto encode = [is_bcd](const std::uint32_t value) {
		return is_bcd ? to_bcd(value) : static_cast<std::uint8_t>(value);
	};
	std::uint8_t hour = encode(time.hour);
	if ((status_b & B_24_HOUR) == 0) {	// 12-hour: 0 is 12 AM, 12 is 12 PM
		hour = static_cast<std::uint8_t>(encode(time.hour % 12 == 0 ? 12 : time.hour % 12) | (time.hour >= 12 ? HOUR_PM : 0));
	}
	const interrupts::Off off;
	write_register(STATUS_B, static_cast<std::uint8_t>(status_b | B_SET));
	write_register(SECONDS, encode(time.second));
	write_register(MINUTES, encode(time.minute));
	write_register(HOURS, hour);
	write_register(WEEKDAY, encode(weekday_of(time)));
	write_register(DAY, encode(time.day));
	write_register(MONTH, encode(time.month));
	write_register(YEAR, encode(time.year % 100));
	if (century != 0) {
		write_register(century, encode(time.year / 100));
	}
	write_register(STATUS_B, static_cast<std::uint8_t>(status_b & ~B_SET));
	return true;
}

} // namespace qos::rtc
