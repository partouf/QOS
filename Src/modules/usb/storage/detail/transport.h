// A USB disk's Bulk-Only Transport and its SCSI commands (transport.cpp):
// a command, its data and the answer; why it was refused
#pragma once

#include "bulk.h"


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

	char *data() const;
	static constexpr std::uint32_t PAGE = 4096;
};

// The other programs on this core go on while one waits
class Hold {
public:
	explicit Hold(Device &device);
	~Hold();
	Hold(const Hold &) = delete;
	Hold &operator=(const Hold &) = delete;

private:
	Device &device_;
};

std::uint32_t big_endian(const void *from);
void start_anew(Device &device);
Result carry_out(Device &device, const std::uint8_t unit, const std::span<const std::uint8_t> bytes,
	const std::uint32_t data_bytes);
Result ask(Device &device, const std::uint8_t unit, const std::span<const std::uint8_t> bytes, const std::uint32_t data_bytes);

} // namespace usb::storage::detail
