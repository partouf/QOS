// Bringing a BCM5709/5716 up, step by step (bring_up.h)
#include "bring_up.h"

#include "registers.h"
#include "report.h"

#include "qos/modules/uptime.h"

#include <cstring>

namespace bce::bring_up::detail {

constexpr std::uint32_t PAGE_SHIFT = 12;	// the chip's pages are the host's: 4KB
constexpr std::uint32_t CONTEXT_INITIALISE_TIMEOUT = 10;	// milliseconds
constexpr std::uint32_t MANAGEMENT_START_TIMEOUT = 300;	// milliseconds

// The early production steps the driver refuses (chip id without its low
// four bits): 5709 A0, B0, B1, B2. The A1 is refused for its revision:
// lib/bce.fw holds only the RV2P programs for the later ones.
constexpr std::uint32_t EARLY_STEPS[] = {0x57090000, 0x57091000, 0x57091010, 0x57091020};

// Coalescing: how many BDs, and how many microseconds, before the chip
// writes the status block again (the same while an interrupt is pending)
constexpr std::uint32_t SEND_TRIP = 20;
constexpr std::uint32_t RECEIVE_TRIP = 6;
constexpr std::uint32_t SEND_TICKS = 80;
constexpr std::uint32_t RECEIVE_TICKS = 18;
constexpr std::uint32_t STATISTICS_TICKS = 0x0F4200;	// about a second
constexpr std::uint32_t STATISTICS_COLLECT_TICKS = 0xBB8;

struct Processor {
	firmware::Target target;
	std::uint32_t registers;
	std::uint32_t scratchpad;
};

// In the order they are loaded
constexpr Processor PROCESSORS[] = {
	{firmware::Target::RXP, registers::RXP_REGISTERS, registers::RXP_SCRATCHPAD},
	{firmware::Target::TXP, registers::TXP_REGISTERS, registers::TXP_SCRATCHPAD},
	{firmware::Target::TPAT, registers::TPAT_REGISTERS, registers::TPAT_SCRATCHPAD},
	{firmware::Target::COM, registers::COM_REGISTERS, registers::COM_SCRATCHPAD},
	{firmware::Target::CP, registers::CP_REGISTERS, registers::CP_SCRATCHPAD},
};

std::uint32_t word_at(const std::span<const std::byte> bytes, const std::uint32_t index)
{
	std::uint32_t word = 0;
	memcpy(&word, bytes.data() + 4 * index, 4);
	return word;
}

// Whether the port is copper: its bond, else the strap (or what overrides
// it), whose SerDes values differ between the two PCI functions
bool is_copper(const chip::Chip &chip)
{
	const auto media = chip.read(registers::MEDIA);
	const auto bond = media & registers::MEDIA_BOND_MASK;
	if (bond == registers::MEDIA_BOND_COPPER) {
		return true;
	}
	if (bond == registers::MEDIA_BOND_SERDES) {
		return false;
	}
	const auto shift = (media & registers::MEDIA_STRAP_OVERRIDE) != 0 ? registers::MEDIA_OVERRIDE_SHIFT
									     : registers::MEDIA_STRAP_SHIFT;
	const auto strap = (media >> shift) & 7;
	if (chip.location().function == 0) {
		return strap != 4 && strap != 5 && strap != 6;
	}
	return strap != 1 && strap != 2 && strap != 4;
}

void halt(chip::Chip &chip, const Processor &processor)
{
	const auto mode = chip.read_internal(processor.registers + registers::PROCESSOR_MODE);
	chip.write_internal(processor.registers + registers::PROCESSOR_MODE, mode | registers::PROCESSOR_MODE_HALT);
	chip.write_internal(processor.registers + registers::PROCESSOR_STATE, registers::PROCESSOR_STATE_CLEAR);
}

void start(chip::Chip &chip, const Processor &processor)
{
	const auto mode = chip.read_internal(processor.registers + registers::PROCESSOR_MODE);
	chip.write_internal(processor.registers + registers::PROCESSOR_STATE, registers::PROCESSOR_STATE_CLEAR);
	chip.write_internal(processor.registers + registers::PROCESSOR_MODE, mode & ~registers::PROCESSOR_MODE_HALT);
}

// A processor halted, its image written into its scratchpad and its start
// address set; started unless it is the RXP
void load(chip::Chip &chip, const firmware::Firmware &firmware, const Processor &processor)
{
	halt(chip, processor);
	std::uint32_t start_address = 0;
	for (const auto &part : firmware.parts) {
		if (part.target != processor.target) {
			continue;
		}
		if (part.kind == firmware::Kind::START) {
			start_address = part.address;
			continue;
		}
		const auto at = processor.scratchpad + (part.address - firmware::PROCESSOR_VIEW);
		for (std::uint32_t i = 0; i < part.length / 4; ++i) {
			const auto word = part.kind == firmware::Kind::CONTENTS ? word_at(part.contents, i) : 0;
			chip.write_internal(at + 4 * i, word);
		}
	}
	chip.write_internal(processor.registers + registers::PROCESSOR_INSTRUCTION, 0);
	chip.write_internal(processor.registers + registers::PROCESSOR_PROGRAM_COUNTER, start_address);
	if (processor.target != firmware::Target::RXP) {
		start(chip, processor);
	}
}

// An RV2P program, instruction by instruction (two words each), then that
// program reset; it runs once the RV2P's stall bits clear (set_up)
void load_rv2p(const chip::Chip &chip, const firmware::Firmware &firmware, const firmware::Target target)
{
	const bool is_first = target == firmware::Target::RV2P_PROGRAM_1;
	for (const auto &part : firmware.parts) {
		if (part.target != target) {
			continue;
		}
		for (std::uint32_t i = 0; i < part.length / 8; ++i) {
			chip.write(registers::RV2P_INSTRUCTION_HIGH, word_at(part.contents, 2 * i));
			chip.write(registers::RV2P_INSTRUCTION_LOW, word_at(part.contents, 2 * i + 1));
			chip.write(is_first ? registers::RV2P_PROGRAM_1_ADDRESS : registers::RV2P_PROGRAM_2_ADDRESS,
				i | registers::RV2P_ADDRESS_WRITE);
		}
	}
	chip.write(registers::RV2P_COMMAND,
		is_first ? registers::RV2P_COMMAND_RESET_PROGRAM_1 : registers::RV2P_COMMAND_RESET_PROGRAM_2);
}

// The context memory set up (the 5709 keeps it in host pages); false if
// the chip doesn't finish
bool set_up_contexts(const chip::Chip &chip, const std::uint32_t card, const std::span<const std::uint32_t> pages)
{
	chip.write(registers::CONTEXT_COMMAND, registers::CONTEXT_COMMAND_ENABLED | registers::CONTEXT_COMMAND_INITIALISE
		| registers::CONTEXT_COMMAND_FIELD_12 | (PAGE_SHIFT - 8) << registers::CONTEXT_COMMAND_PAGE_SHIFT);
	const auto start = uptime::milliseconds();
	while ((chip.read(registers::CONTEXT_COMMAND) & registers::CONTEXT_COMMAND_INITIALISE) != 0) {
		if (uptime::milliseconds() - start > CONTEXT_INITIALISE_TIMEOUT) {
			auto line = report::line(card);
			report::say(line.add("context memory: initialisation did not finish, command ")
				.add_hex(chip.read(registers::CONTEXT_COMMAND)));
			return false;
		}
	}
	for (std::uint32_t i = 0; i < pages.size(); ++i) {
		chip.write(registers::CONTEXT_PAGE_LOW, (pages[i] & 0xFFFFFFF0) | registers::CONTEXT_PAGE_VALID);
		chip.write(registers::CONTEXT_PAGE_HIGH, 0);
		chip.write(registers::CONTEXT_PAGE_CONTROL, i | registers::CONTEXT_PAGE_BUSY);
		const auto page_start = uptime::milliseconds();
		while ((chip.read(registers::CONTEXT_PAGE_CONTROL) & registers::CONTEXT_PAGE_BUSY) != 0) {
			if (uptime::milliseconds() - page_start > CONTEXT_INITIALISE_TIMEOUT) {
				auto line = report::line(card);
				report::say(line.add("context memory: page ").add_number(i).add(" not taken"));
				return false;
			}
		}
	}
	return true;
}

} // namespace bce::bring_up::detail

namespace bce::bring_up {

bool identify(chip::Chip &chip, const std::uint32_t card, Identity &identity)
{
	identity.chip_id = chip.read(registers::CHIP_ID);
	auto line = report::line(card);
	line.add("chip id ").add_hex(identity.chip_id);
	if ((identity.chip_id & registers::CHIP_NUMBER_MASK) != registers::CHIP_NUMBER_5709) {
		report::say(line.add(": not a 5709/5716 (wrong chip, or the register window is off)"));
		return false;
	}
	const auto step = identity.chip_id & registers::CHIP_STEP_MASK;
	for (const auto early : detail::EARLY_STEPS) {
		if (step == early) {
			report::say(line.add(": an early production step, not supported"));
			return false;
		}
	}
	if ((identity.chip_id & registers::CHIP_REVISION_MASK) == 0) {
		report::say(line.add(": revision A, not supported (no RV2P programs for it)"));
		return false;
	}
	if (!detail::is_copper(chip)) {
		report::say(line.add(": a SerDes (fibre/backplane) port, not supported; media ")
			.add_hex(chip.read(registers::MEDIA)));
		return false;
	}
	chip.find_shared_memory();
	identity.bootcode_version = chip.read_shared(registers::SHARED_BOOTCODE_VERSION);
	line.add(", copper, shared memory at ").add_hex(chip.shared_base()).add(", bootcode ")
		.add_number(identity.bootcode_version >> 24).add(".").add_number(identity.bootcode_version >> 16 & 0xFF)
		.add(".").add_number(identity.bootcode_version >> 8 & 0xFF);

	identity.has_management = false;
	if ((chip.read_shared(registers::SHARED_PORT_FEATURES) & registers::PORT_FEATURE_MANAGEMENT) != 0) {
		const auto start = uptime::milliseconds();
		auto condition = chip.read_shared(registers::SHARED_CONDITION) & registers::CONDITION_MANAGEMENT_MASK;
		while (condition == 0 && uptime::milliseconds() - start < detail::MANAGEMENT_START_TIMEOUT) {
			chip::wait_milliseconds(10);
			condition = chip.read_shared(registers::SHARED_CONDITION) & registers::CONDITION_MANAGEMENT_MASK;
		}
		identity.has_management = condition != 0 && condition != registers::CONDITION_MANAGEMENT_MASK;
		line.add(identity.has_management ? ", management firmware running" : ", management firmware enabled, not running");
	} else {
		line.add(", no management firmware");
	}
	report::say(line);
	return true;
}

bool reset(chip::Chip &chip, const std::uint32_t card)
{
	// what management firmware may rely on (the link it negotiated) is put back after
	constexpr std::uint32_t MAC_MODE_KEPT = registers::MAC_MODE_PORT_MASK | registers::MAC_MODE_HALF_DUPLEX
		| registers::MAC_MODE_2500;
	const auto mac_mode = chip.read(registers::MAC_MODE) & MAC_MODE_KEPT;

	chip.write(registers::BLOCKS_DISABLE, registers::BLOCK_TX_DMA | registers::BLOCK_DMA_ENGINE | registers::BLOCK_RX_DMA
		| registers::BLOCK_HOST_COALESCING);
	chip.read(registers::BLOCKS_DISABLE);
	chip::wait_milliseconds(1);
	chip.clear_bits(registers::CORE_CONTROL, registers::CORE_CONTROL_DMA);

	if (!chip.tell_bootcode(registers::MESSAGE_RESET | registers::STEP_BEFORE_RESET)) {
		auto line = report::line(card);
		report::say(line.add("reset: the bootcode didn't answer before the reset (going on), its mailbox ")
			.add_hex(chip.last_bootcode_answer()));
	}
	chip.write_shared(registers::SHARED_RESET_SIGNATURE, registers::RESET_SIGNATURE_SOFT);
	chip.read(registers::CHIP_ID);	// what is under way finishes first
	chip.write(registers::MISC_COMMAND, registers::MISC_COMMAND_SOFTWARE_RESET);
	chip.read(registers::MISC_COMMAND);
	chip::wait_milliseconds(1);
	chip.enable_window();

	const auto swap = chip.read(registers::SWAP_TEST);
	if (swap != registers::SWAP_TEST_EXPECTED) {
		auto line = report::line(card);
		report::say(line.add("reset: the chip doesn't answer after the reset, byte order test read ").add_hex(swap));
		return false;
	}
	if (!chip.tell_bootcode(registers::MESSAGE_RESET | registers::STEP_AFTER_RESET)) {
		auto line = report::line(card);
		report::say(line.add("reset: the bootcode didn't finish its setup after the reset, its mailbox ")
			.add_hex(chip.last_bootcode_answer()));
		return false;
	}
	const auto capabilities = chip.read_shared(registers::SHARED_BOOTCODE_CAPABILITIES);
	if ((capabilities & registers::CAPABILITIES_SIGNATURE_MASK) == registers::BOOTCODE_CAPABILITIES_SIGNATURE
		&& (capabilities & registers::CAPABILITY_KEEP_VLAN) == registers::CAPABILITY_KEEP_VLAN) {
		chip.write_shared(registers::SHARED_DRIVER_CAPABILITIES,
			registers::DRIVER_CAPABILITIES_SIGNATURE | registers::CAPABILITY_KEEP_VLAN);
	}
	chip.write(registers::MAC_MODE, (chip.read(registers::MAC_MODE) & ~MAC_MODE_KEPT) | mac_mode);
	report::say(card, "reset: done, the bootcode answered");
	return true;
}

bool set_up(chip::Chip &chip, const std::uint32_t card, const firmware::Firmware &firmware,
	const std::span<const std::uint32_t> context_pages, const bool has_management)
{
	chip.write(registers::INTERRUPT_ACKNOWLEDGE, registers::INTERRUPT_MASKED);
	chip.read(registers::INTERRUPT_ACKNOWLEDGE);
	chip.write(registers::DMA_CONFIG, registers::DMA_CONFIG_LITTLE_ENDIAN_HOST | registers::DMA_CONFIG_READ_CHANNELS
		| registers::DMA_CONFIG_WRITE_CHANNELS | registers::DMA_CONFIG_FIELD_20 | registers::DMA_CONFIG_CLOCK_COMPENSATION);
	chip.write(registers::BLOCKS_ENABLE, registers::BLOCK_HOST_COALESCING | registers::BLOCK_RV2P | registers::BLOCK_CONTEXT);
	if (!detail::set_up_contexts(chip, card, context_pages)) {
		return false;
	}
	report::say(card, "context memory: ready");

	detail::load_rv2p(chip, firmware, firmware::Target::RV2P_PROGRAM_1);
	detail::load_rv2p(chip, firmware, firmware::Target::RV2P_PROGRAM_2);
	for (const auto &processor : detail::PROCESSORS) {
		detail::load(chip, firmware, processor);
	}
	auto line = report::line(card);
	line.add("firmware: loaded, RXP program counter ")
		.add_hex(chip.read_internal(registers::RXP_REGISTERS + registers::PROCESSOR_PROGRAM_COUNTER))
		.add(", TXP mode ").add_hex(chip.read_internal(registers::TXP_REGISTERS + registers::PROCESSOR_MODE));
	report::say(line);

	if (has_management) {
		chip.set_bits(registers::MANAGEMENT_FRAMES, registers::MANAGEMENT_FRAMES_ENABLE);
	}
	auto mq = chip.read(registers::MQ_CONFIG) & ~registers::MQ_CONFIG_BYPASS_BLOCK_MASK;
	chip.write(registers::MQ_CONFIG, mq | registers::MQ_CONFIG_BIN_MODE);
	chip.write(registers::MQ_BYPASS_WINDOW_START, registers::MQ_WINDOW);
	chip.write(registers::MQ_WINDOW_END, registers::MQ_WINDOW);
	chip.write(registers::RV2P_CONFIG, (detail::PAGE_SHIFT - 8) << registers::RV2P_CONFIG_PAGE_SHIFT);
	const auto tbdr = chip.read(registers::TBDR_CONFIG) & ~registers::TBDR_CONFIG_PAGE_MASK;
	chip.write(registers::TBDR_CONFIG, tbdr | (detail::PAGE_SHIFT - 8) << registers::TBDR_CONFIG_PAGE_SHIFT
		| registers::TBDR_CONFIG_FIELD_6);
	chip.write_internal(registers::RXP_MATCH_CONTROL, 0);
	return true;
}

qos::net::MacAddress mac_address(chip::Chip &chip)
{
	const auto high = chip.read_shared(registers::SHARED_MAC_HIGH);
	const auto low = chip.read_shared(registers::SHARED_MAC_LOW);
	return {{static_cast<std::uint8_t>(high >> 8), static_cast<std::uint8_t>(high), static_cast<std::uint8_t>(low >> 24),
		static_cast<std::uint8_t>(low >> 16), static_cast<std::uint8_t>(low >> 8), static_cast<std::uint8_t>(low)}};
}

bool start_blocks(chip::Chip &chip, const std::uint32_t card, const qos::net::MacAddress &mac,
	const std::uint32_t status_block, const std::uint32_t statistics_block, const bool has_management,
	const bool has_interrupts)
{
	const auto *const m = mac.bytes;
	chip.write(registers::MAC_ADDRESS_HIGH, std::uint32_t{m[0]} << 8 | m[1]);
	chip.write(registers::MAC_ADDRESS_LOW, std::uint32_t{m[2]} << 24 | std::uint32_t{m[3]} << 16 | std::uint32_t{m[4]} << 8 | m[5]);
	chip.write(registers::MAC_BACKOFF_SEED, m[0] + (std::uint32_t{m[1]} << 8) + (std::uint32_t{m[2]} << 16) + m[3]
		+ (std::uint32_t{m[4]} << 8) + (std::uint32_t{m[5]} << 16));
	chip.write(registers::MAC_ATTENTION_ENABLE, registers::MAC_ATTENTION_LINK);

	chip.write(registers::HC_STATUS_LOW, status_block);
	chip.write(registers::HC_STATUS_HIGH, 0);
	chip.write(registers::HC_STATISTICS_LOW, statistics_block);
	chip.write(registers::HC_STATISTICS_HIGH, 0);
	chip.write(registers::HC_SEND_TRIP, detail::SEND_TRIP << 16 | detail::SEND_TRIP);
	chip.write(registers::HC_RECEIVE_TRIP, detail::RECEIVE_TRIP << 16 | detail::RECEIVE_TRIP);
	chip.write(registers::HC_SEND_TICKS, detail::SEND_TICKS << 16 | detail::SEND_TICKS);
	chip.write(registers::HC_RECEIVE_TICKS, detail::RECEIVE_TICKS << 16 | detail::RECEIVE_TICKS);
	chip.write(registers::HC_STATISTICS_TICKS, detail::STATISTICS_TICKS);
	chip.write(registers::HC_STATISTICS_COLLECT_TICKS, detail::STATISTICS_COLLECT_TICKS);
	chip.write(registers::HC_COMPLETION_TRIP, 0);
	chip.write(registers::HC_COM_TICKS, 0);
	chip.write(registers::HC_COMMAND_TICKS, 0);
	chip.write(registers::HC_CONFIG, registers::HC_CONFIG_RECEIVE_TIMER | registers::HC_CONFIG_SEND_TIMER
		| registers::HC_CONFIG_COLLECT_STATISTICS
		| (has_interrupts ? registers::HC_CONFIG_ONE_SHOT | registers::HC_CONFIG_IN_INTERRUPT : 0));
	chip.write(registers::HC_COMMAND, registers::HC_COMMAND_CLEAR_STATISTICS);

	const auto signature = chip.read_shared(registers::SHARED_DEVICE_SIGNATURE);
	if ((signature & registers::DEVICE_SIGNATURE_MASK) != registers::DEVICE_SIGNATURE_VALUE) {
		auto line = report::line(card);
		report::say(line.add("start: the bootcode isn't running, its signature reads ").add_hex(signature));
		return false;
	}
	chip.set_bits(registers::CORE_CONTROL, registers::CORE_CONTROL_DMA);
	if (!chip.tell_bootcode(registers::MESSAGE_RESET | registers::STEP_BEFORE_MAC)) {
		auto line = report::line(card);
		report::say(line.add("start: the bootcode didn't answer before the MAC starts, its mailbox ")
			.add_hex(chip.last_bootcode_answer()));
		return false;
	}
	chip.write(registers::HC_ATTENTION_ENABLE, registers::HC_ATTENTION_LINK);
	detail::start(chip, detail::PROCESSORS[0]);	// the RXP
	if (has_management) {
		chip.clear_bits(registers::MANAGEMENT_FRAMES, registers::MANAGEMENT_FRAMES_ENABLE);
	}
	chip.write(registers::BLOCKS_ENABLE, registers::BLOCKS_ALL);
	chip.read(registers::BLOCKS_ENABLE);
	chip::wait_milliseconds(1);
	auto line = report::line(card);
	report::say(line.add("blocks started, status block at ").add_hex(status_block));
	return true;
}

} // namespace bce::bring_up
