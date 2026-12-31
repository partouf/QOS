// The namespaces as disks (disks.h)
#include "disks.h"

#include "controller.h"
#include "registers.h"
#include "transfer.h"

#include "qos/memory.h"
#include "qos/text_line.h"
#include "qos/abi/hardware.h"
#include "qos/modules/ata.h"
#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/modules/pci.h"

#include <algorithm>

namespace nvme::disks::detail {

QOS_HARDWARE(DRIVEN) = {
	qos::hardware::pci_class("NVMe disk", PCI_CLASS, PCI_SUBCLASS, PCI_INTERFACE),
};

std::uint32_t added;

struct NamespaceDisk {
	Controller *controller;
	std::uint32_t number;
	identify::NamespaceFacts facts;
};

NamespaceDisk &disk_of(const std::uintptr_t context)
{
	return *reinterpret_cast<NamespaceDisk *>(context);
}

bool read(const std::uintptr_t context, const std::uint64_t sector, const std::uint32_t count, void *out)
{
	auto &disk = disk_of(context);
	return disk.controller->read(disk.number, disk.facts, sector, count, static_cast<std::uint8_t *>(out));
}

std::uint32_t report(const std::uintptr_t context, const ata::Report kind, const std::span<std::uint8_t, ata::REPORT_SIZE> out)
{
	return kind == ata::Report::NVME_HEALTH && disk_of(context).controller->health(out) ? ata::REPORT_SIZE : 0;
}

void log(const pci::Device &device, const std::string_view what)
{
	qos::TextLine line;
	line.add("nvme: controller ").add_number(device.bus).add(":").add_number(device.slot).add(".").add_number(device.function)
		.add(": ").add(what).add("\n");
	debug::log(line.view());
}

// The controller's registers mapped, reading and writing memory allowed,
// its interrupt off; nullptr if it can't be used
Controller *enabled(const std::uint32_t index, const pci::Device &device)
{
	constexpr std::uint64_t MOST_REGISTERS = 64 * 1024;	// enough for the first doorbells
	pci::Bar bar;
	if (!pci::bar(index, REGISTERS_BAR, bar) || (bar.flags & pci::BAR_IO) != 0) {
		log(device, "no registers");
		return nullptr;
	}
	const auto size = static_cast<std::uint32_t>(std::min(bar.size, MOST_REGISTERS));
	const auto registers = memory::map_device(static_cast<std::uint32_t>(bar.address),
		static_cast<std::uint32_t>(bar.address >> 32), size);
	if (registers == 0) {
		log(device, "its registers can't be mapped");
		return nullptr;
	}
	const auto command = pci::read(device.bus, device.slot, device.function, pci::COMMAND);
	pci::write(device.bus, device.slot, device.function, pci::COMMAND,
		(command & 0xFFFF) | pci::COMMAND_MEMORY | pci::COMMAND_BUS_MASTER | pci::COMMAND_NO_INTERRUPTS);
	return new Controller{registers, size};
}

void add_namespaces(Controller &controller, const pci::Device &device)
{
	std::uint32_t numbers[ata::DISKS];
	const auto found = controller.namespaces(numbers);
	for (std::uint32_t i = 0; i < found; ++i) {
		identify::NamespaceFacts facts;
		if (!controller.facts(numbers[i], facts)) {
			log(device, "a namespace that is empty or in a format this module can't read");
			continue;
		}
		auto *const disk = new NamespaceDisk{&controller, numbers[i], facts};
		ata::AddedDisk given{};
		given.sectors = facts.blocks << (facts.block_bits - transfer::SECTOR_BITS);
		given.block_sectors = 1u << (facts.block_bits - transfer::SECTOR_BITS);
		given.context = reinterpret_cast<std::uintptr_t>(disk);
		given.read = &read;
		given.report = &report;
		given.model_length = static_cast<std::uint32_t>(controller.model().size());
		memcpy(given.model, controller.model().data(), given.model_length);
		if (!ata::add_disk(given)) {
			log(device, "ata has no number left for its disk");
			delete disk;
			return;
		}
		++added;
	}
}

} // namespace nvme::disks::detail

namespace nvme::disks {

void find()
{
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device); ++index) {
		if (!qos::hardware::is_driven(detail::DRIVEN, device)) {
			continue;
		}
		auto *const controller = detail::enabled(index, device);
		if (controller == nullptr) {
			continue;
		}
		// one that isn't ready keeps its memory: the device may still write there
		if (const auto why = controller->start(); !why.empty()) {
			detail::log(device, why);
			continue;
		}
		detail::log(device, controller->model());
		detail::add_namespaces(*controller, device);
	}
}

std::uint32_t count()
{
	return detail::added;
}

} // namespace nvme::disks
