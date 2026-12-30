#include "card.h"

#include "qos/abi/hardware.h"
#include "qos/io.h"
#include "qos/modules/memory.h"
#include "qos/modules/pci.h"

#include <cstdint>

namespace bochsvga::card::detail {

QOS_HARDWARE(DRIVEN) = {qos::hardware::pci_devices("QEMU's VGA (Bochs)", 0x1234, 0x1111, 0x1111)};

constexpr std::uint16_t INDEX = 0x1CE;
constexpr std::uint16_t DATA = 0x1CF;
enum Setting : std::uint16_t {
	WIDTH = 1,
	HEIGHT = 2,
	BITS = 3,
	ENABLE = 4,
	FIRST_ROW = 9,		// the first row of the memory that is shown
};
constexpr std::uint16_t ENABLED = 1u << 0;
constexpr std::uint16_t IN_ONE_PIECE = 1u << 6;	// the whole memory at BAR 0
constexpr std::uint16_t KEEP_MEMORY = 1u << 7;
constexpr std::uint16_t OFF = 0;

constexpr std::uint32_t PIXEL = sizeof(std::uint32_t);
// The start of the memory is the VGA's: the text and the font stay there
constexpr std::uint32_t VGA_MEMORY = 1024 * 1024;

std::uint32_t memory_address;	// physical; 0: no card
std::uint32_t memory_size;
std::uintptr_t mapped;		// all that was ever asked for: one size at a time
std::uint32_t mapped_bytes;
std::uint16_t first_rows[2];	// of the two pictures
std::uint32_t shown;		// which

void set(const Setting setting, const std::uint16_t value)
{
	qos::outw(INDEX, setting);
	qos::outw(DATA, value);
}

std::uint16_t get(const Setting setting)
{
	qos::outw(INDEX, setting);
	return qos::inw(DATA);
}

// The VGA's registers behind an index port. Switching to a picture changes
// some of them, and switching back doesn't undo that.
struct Group {
	std::uint16_t port;
	std::uint8_t count;
};
constexpr std::uint16_t CONTROLLER = 0x3D4;
constexpr Group GROUPS[] = {{0x3C4, 5}, {0x3CE, 9}, {CONTROLLER, 25}};
constexpr std::uint32_t MOST_REGISTERS = 25;
constexpr std::uint8_t PROTECTION = 0x11;	// of the controller: bit 7 protects registers 0 to 7
std::uint8_t saved[3][MOST_REGISTERS];

void save()
{
	for (std::uint32_t group = 0; group < 3; ++group) {
		for (std::uint8_t i = 0; i < GROUPS[group].count; ++i) {
			qos::outb(GROUPS[group].port, i);
			saved[group][i] = qos::inb(GROUPS[group].port + 1);
		}
	}
}

void restore()
{
	constexpr std::uint8_t PROTECTED = 1u << 7;
	qos::outb(CONTROLLER, PROTECTION);
	qos::outb(CONTROLLER + 1, static_cast<std::uint8_t>(saved[2][PROTECTION] & ~PROTECTED));
	for (std::uint32_t group = 0; group < 3; ++group) {
		for (std::uint8_t i = 0; i < GROUPS[group].count; ++i) {
			if (group == 2 && i == PROTECTION) {
				continue;	// last: it may protect the others
			}
			qos::outb(GROUPS[group].port, i);
			qos::outb(GROUPS[group].port + 1, saved[group][i]);
		}
	}
	qos::outb(CONTROLLER, PROTECTION);
	qos::outb(CONTROLLER + 1, saved[2][PROTECTION]);
}

} // namespace bochsvga::card::detail

namespace bochsvga::card {

bool find()
{
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device); ++index) {
		pci::Bar bar;
		if (qos::hardware::is_driven(detail::DRIVEN, device) && pci::bar(index, 0, bar)
			&& (bar.flags & pci::BAR_IO) == 0 && bar.address >> 32 == 0) {
			detail::memory_address = static_cast<std::uint32_t>(bar.address);
			detail::memory_size = static_cast<std::uint32_t>(bar.size);
			return true;
		}
	}
	return false;
}

bool is_found()
{
	return detail::memory_address != 0;
}

Shown show(const std::uint32_t width, const std::uint32_t height)
{
	constexpr std::uint32_t MOST = 4096;	// so nothing below overflows
	if (width == 0 || height == 0 || width > MOST || height > MOST || width % 8 != 0) {
		return {0, 0, 0};
	}
	const auto pitch = width * detail::PIXEL;
	const auto first_row = (detail::VGA_MEMORY + pitch - 1) / pitch;
	const auto one = pitch * height;
	if (first_row * pitch + one > detail::memory_size) {
		return {0, 0, 0};
	}
	const bool has_two = first_row * pitch + 2 * one <= detail::memory_size;
	const auto bytes = has_two ? 2 * one : one;
	if (detail::mapped_bytes < first_row * pitch + bytes) {
		detail::mapped_bytes = first_row * pitch + bytes;
		detail::mapped = memory::map_combining(detail::memory_address, 0, detail::mapped_bytes);
		if (detail::mapped == 0) {
			detail::mapped_bytes = 0;
			return {0, 0, 0};
		}
	}
	detail::save();
	detail::set(detail::ENABLE, detail::OFF);	// a size is only taken then
	detail::set(detail::WIDTH, static_cast<std::uint16_t>(width));
	detail::set(detail::HEIGHT, static_cast<std::uint16_t>(height));
	detail::set(detail::BITS, 32);
	detail::set(detail::ENABLE, detail::ENABLED | detail::IN_ONE_PIECE | detail::KEEP_MEMORY);
	detail::set(detail::FIRST_ROW, static_cast<std::uint16_t>(first_row));
	if (detail::get(detail::WIDTH) != width || detail::get(detail::HEIGHT) != height) {
		show_text();
		return {0, 0, 0};
	}
	detail::first_rows[0] = static_cast<std::uint16_t>(first_row);
	detail::first_rows[1] = static_cast<std::uint16_t>(first_row + height);
	detail::shown = 0;
	const auto pixels = detail::mapped + first_row * pitch;
	return {pixels, has_two ? pixels + one : 0, pitch};
}

void flip()
{
	detail::shown = 1 - detail::shown;
	detail::set(detail::FIRST_ROW, detail::first_rows[detail::shown]);
}

void show_text()
{
	detail::set(detail::ENABLE, detail::OFF);
	detail::restore();
}

} // namespace bochsvga::card
