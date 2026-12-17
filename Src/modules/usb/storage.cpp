// USB disks (see storage.h). The numbers: "USB Mass Storage Class,
// Bulk-Only Transport" 1.0; SCSI's SPC-2 and SBC.
#include "storage.h"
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

constexpr std::uint32_t SECTOR = 512;
constexpr std::uint32_t MOST_SECTORS = BulkDevice::MOST_BYTES / SECTOR;	// of one command
constexpr std::uint32_t MOST_UNITS = 4;		// slots of a reader
constexpr std::uint32_t COMMAND_TIME = 5000;	// milliseconds
constexpr std::uint32_t LOOK_AGAIN = 1000;	// milliseconds a look counts
constexpr std::uint32_t REST = 200;		// microseconds

// Requests to the interface
constexpr std::uint8_t RESET = 0xFF;
constexpr std::uint8_t LAST_UNIT = 0xFE;

// The command goes out in one of these, the answer comes in the other
struct Command {
	std::uint32_t signature;
	std::uint32_t tag;
	std::uint32_t data_bytes;
	std::uint8_t flags;	// bit 7: data comes in
	std::uint8_t unit;
	std::uint8_t length;
	std::uint8_t bytes[16];
} __attribute__((packed));
static_assert(sizeof(Command) == 31);
constexpr std::uint32_t COMMAND_SIGNATURE = 0x43425355;	// "USBC"
constexpr std::uint8_t DATA_IN = 0x80;

struct Answer {
	std::uint32_t signature;
	std::uint32_t tag;
	std::uint32_t left;	// of the data
	std::uint8_t status;	// 0: done, 1: refused (REQUEST_SENSE says why), 2: confused
} __attribute__((packed));
static_assert(sizeof(Answer) == 13);
constexpr std::uint32_t ANSWER_SIGNATURE = 0x53425355;	// "USBS"
constexpr std::uint32_t ANSWER_OFFSET = 64;	// in the first page, the command before it

enum Scsi : std::uint8_t {
	TEST_UNIT_READY = 0x00,
	REQUEST_SENSE = 0x03,
	INQUIRY = 0x12,
	READ_CAPACITY = 0x25,
	READ = 0x28,
};
constexpr std::uint32_t INQUIRY_BYTES = 36;
constexpr std::uint32_t SENSE_BYTES = 18;
constexpr std::uint8_t DIRECT_ACCESS = 0;	// a disk, INQUIRY's first byte, bits 0-4

// Why a command was refused
struct Sense {
	std::uint8_t key;
	std::uint8_t code;
};
constexpr std::uint8_t NOT_READY = 2;
constexpr std::uint8_t ATTENTION = 6;		// something changed since the last command
constexpr std::uint8_t NO_MEDIUM = 0x3A;

enum class Result : std::uint8_t {
	DONE,
	REFUSED,	// sense says why
	FAILED,		// the device doesn't do it at all
};

// A device with its units; one command at a time
struct Device {
	BulkDevice *bulk;
	std::uint8_t interface;
	std::uint8_t units;
	bool is_gone;		// it stopped answering
	std::uint32_t is_taken;	// the lock: whoever has it may rest
	std::uint32_t tag;
	std::uintptr_t memory;	// a page for command and answer, then the data's
	std::uint32_t physical;
	Sense sense;

	char *data() const { return reinterpret_cast<char *>(memory + PAGE); }
	static constexpr std::uint32_t PAGE = 4096;
};

struct Unit {
	Device *device;
	std::uint8_t number;
	std::uint32_t medium;	// another number for each one put in; 0: none
	std::uint32_t sectors;
	std::uint32_t looked_at;	// uptime::milliseconds
	bool has_looked;
};

// The other programs on this core go on while one waits
class Hold {
public:
	explicit Hold(Device &device) : device_{device}
	{
		while (__atomic_exchange_n(&device_.is_taken, 1, __ATOMIC_ACQUIRE) != 0) {
			uptime::nap(REST);
		}
	}
	~Hold() { __atomic_store_n(&device_.is_taken, 0, __ATOMIC_RELEASE); }
	Hold(const Hold &) = delete;
	Hold &operator=(const Hold &) = delete;

private:
	Device &device_;
};

std::uint32_t big_endian(const void *from)
{
	std::uint32_t value;
	memcpy(&value, from, sizeof(value));
	return __builtin_bswap32(value);
}

// The device held for all below

// The transport's own way out when both sides disagree (5.3.4)
void start_anew(Device &device)
{
	const bool is_reset = device.bulk->request(standard::TYPE_CLASS | standard::TO_INTERFACE, RESET, 0, device.interface);
	if (!device.bulk->recover() || !is_reset) {
		device.is_gone = true;
	}
}

// bytes to unit, then up to data_bytes of its answer into data()
Result carry_out(Device &device, const std::uint8_t unit, const std::span<const std::uint8_t> bytes,
	const std::uint32_t data_bytes)
{
	using Outcome = BulkDevice::Outcome;
	if (device.is_gone) {
		return Result::FAILED;
	}
	Command command{COMMAND_SIGNATURE, ++device.tag, data_bytes, DATA_IN, unit, static_cast<std::uint8_t>(bytes.size()), {}};
	memcpy(command.bytes, bytes.data(), bytes.size());
	memcpy(reinterpret_cast<void *>(device.memory), &command, sizeof(command));
	if (device.bulk->send(device.physical, sizeof(command), COMMAND_TIME).outcome != Outcome::DONE) {
		start_anew(device);
		return Result::FAILED;
	}
	std::uint32_t received = 0;
	if (data_bytes != 0) {
		const auto moved = device.bulk->receive(device.physical + Device::PAGE, data_bytes, COMMAND_TIME);
		if (moved.outcome == Outcome::FAILED || (moved.outcome == Outcome::STALLED && !device.bulk->recover())) {
			start_anew(device);
			return Result::FAILED;
		}
		received = moved.bytes;
	}
	auto moved = device.bulk->receive(device.physical + ANSWER_OFFSET, sizeof(Answer), COMMAND_TIME);
	if (moved.outcome == Outcome::STALLED && device.bulk->recover()) {	// 6.7.2: once more then
		moved = device.bulk->receive(device.physical + ANSWER_OFFSET, sizeof(Answer), COMMAND_TIME);
	}
	Answer answer;
	memcpy(&answer, reinterpret_cast<const void *>(device.memory + ANSWER_OFFSET), sizeof(answer));
	if (moved.outcome != Outcome::DONE || moved.bytes != sizeof(answer) || answer.signature != ANSWER_SIGNATURE
		|| answer.tag != device.tag || answer.status > 1) {
		start_anew(device);
		return Result::FAILED;
	}
	if (answer.status == 1) {
		return Result::REFUSED;
	}
	const bool may_be_short = bytes[0] == INQUIRY || bytes[0] == REQUEST_SENSE;
	return received == data_bytes || may_be_short ? Result::DONE : Result::FAILED;
}

// The same, and why if it is refused
Result ask(Device &device, const std::uint8_t unit, const std::span<const std::uint8_t> bytes, const std::uint32_t data_bytes)
{
	const auto result = carry_out(device, unit, bytes, data_bytes);
	if (result == Result::REFUSED) {
		constexpr std::uint8_t SENSE[] = {REQUEST_SENSE, 0, 0, 0, SENSE_BYTES, 0};
		memset(device.data(), 0, SENSE_BYTES);
		device.sense = {};
		if (carry_out(device, unit, SENSE, SENSE_BYTES) == Result::DONE) {
			device.sense = {static_cast<std::uint8_t>(device.data()[2] & 0xF), static_cast<std::uint8_t>(device.data()[12])};
		}
	}
	return result;
}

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
