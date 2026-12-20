// USB disks (see storage.h). The numbers: "USB Mass Storage Class,
// Bulk-Only Transport" 1.0; SCSI's SPC-2 and SBC. The transport is in
// detail/transport.
#include "storage/storage.h"
#include "storage/detail/transport.h"
#include "standard.h"


#include "qos/modules/debug.h"
#include "qos/modules/fs.h"
#include "qos/modules/memory.h"
#include "qos/modules/uptime.h"
#include "qos/text_line.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace usb::storage::detail {

struct Unit {
	Device *device;
	std::uint8_t number;
	std::uint32_t medium;	// another number for each one put in; 0: none
	std::uint32_t sectors;
	std::uint32_t looked_at;	// uptime::milliseconds
	bool has_looked;
};

void take_out(Unit &unit)
{
	unit.medium = 0;
	unit.sectors = 0;
}

// A medium put in: its size; none if it can't be used
void put_in(Unit &unit)
{
	constexpr std::uint8_t CAPACITY[10] = {READ_CAPACITY};
	constexpr std::uint32_t CAPACITY_BYTES = 8;	// the last sector, and a sector's size
	static constinit std::uint32_t last_medium = 0;
	take_out(unit);
	if (ask(*unit.device, unit.number, CAPACITY, CAPACITY_BYTES) != Result::DONE) {
		return;
	}
	const auto last = big_endian(unit.device->data());
	const auto size = big_endian(unit.device->data() + 4);
	if (size != SECTOR || last == 0xFFFFFFFF) {
		qos::TextLine line;
		debug::print(line.add("usb: a disk with sectors of ").add_number(size).add(" bytes, or over 2TB: not used\n").view());
		return;
	}
	unit.sectors = last + 1;
	unit.medium = __atomic_add_fetch(&last_medium, 1, __ATOMIC_RELAXED);
}

// What is in unit now
void look(Unit &unit)
{
	constexpr std::uint8_t READY[6] = {TEST_UNIT_READY};
	constexpr std::uint32_t TRIES = 20;
	constexpr std::uint32_t BETWEEN = 50000;	// microseconds
	for (std::uint32_t i = 0; i < TRIES; ++i) {
		const auto result = ask(*unit.device, unit.number, READY, 0);
		if (result == Result::DONE) {
			if (unit.medium == 0) {
				put_in(unit);
			}
			return;
		}
		const auto sense = unit.device->sense;
		if (result == Result::FAILED || (sense.key == NOT_READY && sense.code == NO_MEDIUM)) {
			take_out(unit);
			return;
		}
		if (sense.key == ATTENTION) {	// perhaps another one than before
			take_out(unit);
		} else {
			uptime::nap(BETWEEN);	// starting
		}
	}
	take_out(unit);
}

// fs's (fs::RemovableDisk)

bool look_for_fs(const std::uintptr_t argument, fs::DiskState &state)
{
	auto &unit = *reinterpret_cast<Unit *>(argument);
	const Hold hold{*unit.device};
	const auto now = uptime::milliseconds();
	if (!unit.has_looked || now - unit.looked_at >= LOOK_AGAIN) {
		look(unit);
		unit.looked_at = uptime::milliseconds();
		unit.has_looked = true;
	}
	state = {unit.medium, unit.sectors};
	return unit.medium != 0;
}

bool read_for_fs(const std::uintptr_t argument, const std::uint32_t medium, std::uint32_t lba, std::uint32_t count, void *buffer)
{
	auto &unit = *reinterpret_cast<Unit *>(argument);
	auto *to = static_cast<char *>(buffer);
	while (count != 0) {
		const Hold hold{*unit.device};	// for a command, so others get their turn
		if (medium != unit.medium || lba >= unit.sectors || count > unit.sectors - lba) {
			return false;
		}
		const auto sectors = std::min(count, MOST_SECTORS);
		const std::uint8_t command[10] = {READ, 0, static_cast<std::uint8_t>(lba >> 24), static_cast<std::uint8_t>(lba >> 16),
			static_cast<std::uint8_t>(lba >> 8), static_cast<std::uint8_t>(lba), 0, static_cast<std::uint8_t>(sectors >> 8),
			static_cast<std::uint8_t>(sectors), 0};
		if (ask(*unit.device, unit.number, command, sectors * SECTOR) != Result::DONE) {
			unit.has_looked = false;	// taken out, or a bad sector: the next look tells
			if (unit.device->sense.key == ATTENTION || unit.device->is_gone) {
				take_out(unit);
			}
			return false;
		}
		memcpy(to, unit.device->data(), sectors * SECTOR);
		to += sectors * SECTOR;
		lba += sectors;
		count -= sectors;
	}
	return true;
}

// "Generic- Multi-Card": what INQUIRY calls it, without the blanks at the end
std::string_view name_in(const char *inquiry)
{
	constexpr std::uint32_t VENDOR = 8;
	std::string_view name{inquiry + VENDOR, 24};
	const auto end = name.find_last_not_of(" \0");
	return name.substr(0, end == name.npos ? 0 : end + 1);
}

constinit std::uint32_t sticks = 0;
constinit std::uint32_t readers = 0;

bool add_unit(Device &device, const std::uint8_t number)
{
	constexpr std::uint8_t WHO[] = {INQUIRY, 0, 0, 0, INQUIRY_BYTES, 0};
	memset(device.data(), 0, INQUIRY_BYTES);
	auto result = ask(device, number, WHO, INQUIRY_BYTES);
	if (result == Result::REFUSED) {	// attention after its start
		result = ask(device, number, WHO, INQUIRY_BYTES);
	}
	if (result != Result::DONE || (device.data()[0] & 0x1F) != DIRECT_ACCESS) {
		return false;
	}
	const auto called = name_in(device.data());
	const bool is_reader = called.contains("Card") || called.contains("CARD");
	const auto which = ++(is_reader ? readers : sticks);
	qos::TextLine name;
	name.add(is_reader ? "card" : "usb");
	if (which > 1) {
		name.add_number(which);
	}
	auto *unit = new Unit{&device, number, 0, 0, 0, false};
	fs::RemovableDisk disk{{}, reinterpret_cast<std::uintptr_t>(unit), &look_for_fs, &read_for_fs};
	memcpy(disk.name, name.view().data(), std::min(name.view().size(), sizeof(disk.name) - 1));
	const bool is_added = fs::add_disk(disk);
	qos::TextLine line;
	debug::print(line.add("usb: ").add(called).add(is_added ? ": files in /" : ": no room for /").add(name.view()).add("\n").view());
	return is_added;
}

} // namespace usb::storage::detail

namespace usb::storage {

bool add(BulkDevice &bulk, const std::uint8_t interface)
{
	const auto memory = memory::allocate_dma(detail::Device::PAGE + BulkDevice::MOST_BYTES);
	if (memory == 0) {
		return false;
	}
	auto *device = new detail::Device{&bulk, interface, 1, false, 0, 0, memory, memory::physical(memory), {}};
	// one that has no units beyond the first may refuse the question
	const auto last = bulk.ask_byte(standard::DEVICE_TO_HOST | standard::TYPE_CLASS | standard::TO_INTERFACE, detail::LAST_UNIT, 0,
		interface);
	device->units = static_cast<std::uint8_t>(std::min<std::uint32_t>(last.value_or(0) + 1u, detail::MOST_UNITS));
	bool is_any = false;
	for (std::uint8_t unit = 0; unit < device->units; ++unit) {
		is_any = detail::add_unit(*device, unit) || is_any;
	}
	return is_any;
}

} // namespace usb::storage
