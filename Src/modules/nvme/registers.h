#pragma once
// NVMe (NVM Express Base Specification 1.4 and later): the registers and the
// structures in memory the module uses. The controller's registers are its
// PCI BAR 0; its commands and their completions go through pairs of rings
// in memory, and a write to a doorbell register says that a ring moved.

#include <cstdint>

namespace nvme {

constexpr std::uint8_t PCI_CLASS = 0x01;
constexpr std::uint8_t PCI_SUBCLASS = 0x08;
constexpr std::uint8_t PCI_INTERFACE = 0x02;
constexpr std::uint32_t REGISTERS_BAR = 0;

constexpr std::uint32_t CAP = 0x00;	// capabilities (64 bits)
constexpr std::uint32_t VS = 0x08;	// version
constexpr std::uint32_t INTMS = 0x0C;	// interrupts masked
constexpr std::uint32_t CC = 0x14;	// configuration
constexpr std::uint32_t CSTS = 0x1C;	// status
constexpr std::uint32_t AQA = 0x24;	// the admin rings' sizes
constexpr std::uint32_t ASQ = 0x28;	// the admin submission ring (64 bits)
constexpr std::uint32_t ACQ = 0x30;	// the admin completion ring (64 bits)
constexpr std::uint32_t DOORBELLS = 0x1000;

constexpr std::uint32_t CC_ENABLE = 1u << 0;
constexpr std::uint32_t CC_ENTRY_SIZES = 6u << 16 | 4u << 20;	// commands of 2^6 bytes, completions of 2^4
constexpr std::uint32_t CSTS_READY = 1u << 0;
constexpr std::uint32_t CSTS_FATAL = 1u << 1;
constexpr std::uint32_t VERSION_1_1 = 0x00010100;	// the first with the list of namespaces

struct Capabilities {
	std::uint32_t most_entries;	// of a ring
	std::uint32_t timeout_ms;	// for getting ready
	std::uint32_t doorbell_distance;	// bytes from one to the next
	bool has_4kb_pages;
	bool has_nvm_commands;
};

constexpr Capabilities capabilities_of(const std::uint64_t cap)
{
	const auto halves_of_a_second = static_cast<std::uint32_t>(cap >> 24 & 0xFF);
	return {.most_entries = static_cast<std::uint32_t>(cap & 0xFFFF) + 1,
		.timeout_ms = (halves_of_a_second != 0 ? halves_of_a_second : 1) * 500,
		.doorbell_distance = 4u << (cap >> 32 & 0xF),
		.has_4kb_pages = (cap >> 48 & 0xF) == 0,
		.has_nvm_commands = (cap >> 37 & 1) != 0};
}

enum class Admin : std::uint8_t {
	CREATE_SUBMISSION_RING = 0x01,
	GET_LOG = 0x02,
	CREATE_COMPLETION_RING = 0x05,
	IDENTIFY = 0x06,
	SET_FEATURES = 0x09,
};
enum class Io : std::uint8_t {
	READ = 0x02,
};
constexpr std::uint32_t IDENTIFY_NAMESPACE = 0;
constexpr std::uint32_t IDENTIFY_CONTROLLER = 1;
constexpr std::uint32_t IDENTIFY_NAMESPACE_LIST = 2;
constexpr std::uint32_t FEATURE_NUMBER_OF_RINGS = 7;
constexpr std::uint32_t LOG_HEALTH = 2;
constexpr std::uint32_t EVERY_NAMESPACE = 0xFFFFFFFF;

struct Command {
	std::uint8_t operation;
	std::uint8_t flags;	// 0: the data's place as PRP entries
	std::uint16_t id;
	std::uint32_t name_space;
	std::uint64_t reserved;
	std::uint64_t metadata;
	std::uint64_t first_page;	// PRP1
	std::uint64_t second_page;	// PRP2: the second page, or the list of all but the first
	std::uint32_t arguments[6];	// CDW10-15
};
static_assert(sizeof(Command) == 64);

struct Completion {
	std::uint32_t result;
	std::uint32_t reserved;
	std::uint16_t submission_head;
	std::uint16_t submission_ring;
	std::uint16_t id;
	std::uint16_t status;	// bit 0 the phase, which turns over every round; the rest 0: done
};
static_assert(sizeof(Completion) == 16);

} // namespace nvme
