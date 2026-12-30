// The BCM5709/5716 ports (cards.h): found on PCI, numbered in the order pci
// lists them (bce 0 is the first port found, whether or not it starts),
// each started with the firmware of lib/bce.fw and added to netdev. One
// function of the boot processor's background work looks after them all.
#include "cards.h"

#include "card.h"
#include "firmware_file.h"
#include "registers.h"
#include "report.h"

#include "qos/abi/hardware.h"
#include "qos/modules/debug.h"
#include "qos/modules/fs.h"
#include "qos/modules/interrupts.h"
#include "qos/modules/memory.h"
#include "qos/modules/netdev.h"
#include "qos/modules/pci.h"
#include "qos/modules/uptime.h"
#include "qos/text_line.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace bce::cards::detail {

constexpr std::string_view FIRMWARE_PATH = "lib/bce.fw";
QOS_HARDWARE(DRIVEN) = {
	qos::hardware::pci_devices("Broadcom BCM5709 Ethernet", registers::BROADCOM, 0x1639, 0x1639),
	qos::hardware::refused(qos::hardware::pci_devices("Broadcom BCM5709S Ethernet (SerDes)", registers::BROADCOM, 0x163A, 0x163A)),
	qos::hardware::pci_devices("Broadcom BCM5716 Ethernet", registers::BROADCOM, 0x163B, 0x163B),
};

// The ports that run, made by find(); the list doesn't change after that,
// so reading it needs no lock
std::vector<card::Card *> *running;

// The file's bytes, which the parts point into
std::uintptr_t firmware_block;

// lib/bce.fw read whole and checked, with a line saying so; nullptr if
// it is missing or broken. Kept for good when a port uses it.
firmware::Firmware *read_firmware()
{
	const auto size = fs::size(FIRMWARE_PATH);
	if (size == 0 || size > std::numeric_limits<std::uint32_t>::max()) {	// (or fs::NO_SIZE)
		debug::print("bce: no lib/bce.fw (the chip's firmware): no port can be started\n");
		return nullptr;
	}
	const auto block = memory::allocate(static_cast<std::uint32_t>(size));
	if (block == 0) {
		debug::print("bce: no memory for lib/bce.fw\n");
		return nullptr;
	}
	const std::span<char> file{reinterpret_cast<char *>(block), size};
	std::uint32_t done = 0;
	while (done < size) {
		const auto got = fs::read(FIRMWARE_PATH, done, file.subspan(done));
		if (got == fs::FAILED || got == 0) {
			break;
		}
		done += got;
	}
	auto parsed = done == size ? firmware::parse(std::as_bytes(file)) : std::nullopt;
	if (!parsed) {
		qos::TextLine line;
		debug::print(line.add("bce: lib/bce.fw unreadable or not a firmware file (").add_number(done).add(" of ")
			.add_number(size).add(" bytes read)\n").view());
		memory::free(block);
		return nullptr;
	}
	qos::TextLine line;
	line.add("bce: lib/bce.fw read, release ").add_number(parsed->release >> 16).add(".")
		.add_number(parsed->release >> 8 & 0xFF).add(".").add_number(parsed->release & 0xFF).add(":");
	for (std::uint32_t target = 1; target <= firmware::TARGETS; ++target) {
		const auto as_target = static_cast<firmware::Target>(target);
		line.add(" ").add(firmware::name_of(as_target)).add(" ").add_number(firmware::bytes_for(*parsed, as_target));
	}
	debug::print(line.add("\n").view());
	firmware_block = block;
	return new firmware::Firmware{std::move(*parsed)};
}

// "bce 0: BCM5716 on PCI 01:00.0, registers at 0xC0000000 (32768 KB, 128 KB mapped)"
void report_found(const std::uint32_t number, const pci::Device &device, const pci::Bar &bar)
{
	auto line = report::line(number);
	line.add(device.device == 0x163B ? "BCM5716" : device.device == 0x163A ? "BCM5709S" : "BCM5709").add(" on PCI ");
	report::add_byte(line, device.bus).add(":");
	report::add_byte(line, device.slot).add(".").add_number(device.function);
	line.add(", registers at ").add_hex(static_cast<std::uint32_t>(bar.address)).add(" (")
		.add_number(bar.size / 1024).add(" KB, ").add_number(registers::MAPPED_BYTES / 1024).add(" KB mapped)");
	report::say(line);
}

// A port's interrupt (interrupts::attach): on the boot processor, interrupts off
void on_interrupt(const std::uintptr_t port)
{
	reinterpret_cast<card::Card *>(port)->on_interrupt();
}

// Its interrupt as a message (MSI); whether. Before the port starts, which
// sets the chip up for it, and for good: a port that then doesn't start
// may still send one.
bool take_interrupt(card::Card &port, const std::uint32_t index)
{
	interrupts::Message message{};
	if (!interrupts::attach(on_interrupt, reinterpret_cast<std::uintptr_t>(&port), message)) {
		return false;
	}
	if (!pci::enable_msi(index, message.address, message.data)) {
		static_cast<void>(interrupts::detach(message.vector));
		return false;
	}
	return true;
}

// One port: its registers mapped, memory and bus mastering on, started and
// added to netdev; whether it runs
bool start_port(const std::uint32_t index, const pci::Device &device, const std::uint32_t number,
	const firmware::Firmware *firmware)
{
	pci::Bar bar;
	if (!pci::bar(index, 0, bar) || (bar.flags & pci::BAR_IO) != 0 || bar.address == 0) {
		report::say(number, "no memory BAR0: not started");
		return false;
	}
	report_found(number, device, bar);
	if (firmware == nullptr) {
		report::say(number, "not started: no firmware");
		return false;
	}
	if ((bar.address >> 32) != 0 || bar.size < registers::MAPPED_BYTES) {
		report::say(number, "BAR0 above 4GB or too small: not started");
		return false;
	}
	// only the registers the driver uses: the BAR is 32MB, the device window not much more
	const auto mapped = memory::map_device(static_cast<std::uint32_t>(bar.address), 0, registers::MAPPED_BYTES);
	if (mapped == 0) {
		report::say(number, "its registers couldn't be mapped: not started");
		return false;
	}
	const auto command = pci::read(device.bus, device.slot, device.function, pci::COMMAND);
	pci::write(device.bus, device.slot, device.function, pci::COMMAND,
		(command & 0xFFFF) | pci::COMMAND_MEMORY | pci::COMMAND_BUS_MASTER | pci::COMMAND_NO_INTERRUPTS);
	auto *port = new card::Card{mapped, chip::Location{device.bus, device.slot, device.function}, number};
	const bool has_messages = take_interrupt(*port, index);
	report::say(number, has_messages ? "interrupts: messages (MSI)" : "interrupts: none to be had, polled");
	if (!port->start(*firmware, has_messages)) {
		report::say(number, "not started (the line above says why)");
		return false;	// the port and its memory stay: rare, and the chip may still use the memory
	}
	if (!netdev::add("bce", number, reinterpret_cast<std::uintptr_t>(static_cast<qos::net::NetworkDevice *>(port)))) {
		report::say(number, "not added to netdev (its table is full): not usable");
		return false;
	}
	report::say(number, "running, added to netdev as bce and this number");
	running->push_back(port);
	return true;
}

// uptime::in_background: every running port looked after
void look_after_all(std::uintptr_t)
{
	for (auto *port : *running) {
		port->look_after();
	}
}

} // namespace bce::cards::detail

namespace bce::cards {

void find()
{
	detail::running = new std::vector<card::Card *>;
	const firmware::Firmware *firmware = nullptr;	// read for the first port found
	std::uint32_t number = 0;
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device); ++index) {
		if (qos::hardware::is_listed(detail::DRIVEN, device)) {
			if (number == 0) {
				firmware = detail::read_firmware();
			}
			detail::start_port(index, device, number++, firmware);
		}
	}
	if (!detail::running->empty() && !uptime::in_background(&detail::look_after_all, 0)) {
		debug::print("bce: no room for its background work: no heartbeat to the bootcode, the link isn't followed\n");
	}
	if (detail::running->empty() && firmware != nullptr) {
		delete firmware;
		memory::free(detail::firmware_block);
	}
}

std::uint32_t count()
{
	return detail::running->size();
}

} // namespace bce::cards
