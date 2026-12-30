// The AHCI controllers on PCI (see ahci_controller.h)
#include "ahci_controller.h"
#include "qos/abi/hardware.h"
#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/modules/pci.h"
#include "qos/text_line.h"

#include <cstdint>

namespace qos::storage::ahci::detail {

constexpr std::uint8_t IDE_SUBCLASS = 0x01;
QOS_HARDWARE(DRIVEN) = {
	qos::hardware::pci_class("SATA (AHCI)", PCI_CLASS, PCI_SUBCLASS, PCI_INTERFACE),
	qos::hardware::pci_class("IDE", PCI_CLASS, IDE_SUBCLASS),	// by its old ports (disks.cpp), so also without PCI:
	qos::hardware::not_listed("IDE disks at the old ports"),
};

bool is_ahci(const pci::Device &device)
{
	return qos::hardware::is_pci_device(DRIVEN[0], device);
}

// The controller's registers (its ABAR) mapped, its memory decoding and
// bus mastering on, its legacy interrupt off; 0 if it has no usable ABAR
std::uintptr_t enable(const std::uint32_t index, const pci::Device &device)
{
	pci::Bar registers;
	if (!pci::bar(index, ABAR, registers) || (registers.flags & pci::BAR_IO) != 0) {
		return 0;
	}
	const auto mapped = memory::map_device(static_cast<std::uint32_t>(registers.address),
		static_cast<std::uint32_t>(registers.address >> 32), static_cast<std::uint32_t>(registers.size));
	if (mapped == 0) {
		return 0;
	}
	const auto command = pci::read(device.bus, device.slot, device.function, pci::COMMAND);
	pci::write(device.bus, device.slot, device.function, pci::COMMAND,
		(command & 0xFFFF) | pci::COMMAND_MEMORY | pci::COMMAND_BUS_MASTER | pci::COMMAND_NO_INTERRUPTS);
	return mapped;
}

std::uint32_t read_register(const std::uintptr_t abar, const std::uint32_t offset)
{
	return *reinterpret_cast<volatile const std::uint32_t *>(abar + offset);
}

void write_register(const std::uintptr_t abar, const std::uint32_t offset, const std::uint32_t value)
{
	*reinterpret_cast<volatile std::uint32_t *>(abar + offset) = value;
}

// "ahci: controller 00:1F.2, version 0x00010000, ports 0x0000003F"
void log_controller(const pci::Device &device, const std::uintptr_t abar)
{
	TextLine line;
	line.add("ahci: controller ").add_number(device.bus).add(":").add_number(device.slot).add(".").add_number(device.function);
	line.add(", version ").add_hex(read_register(abar, VS)).add(", ports ").add_hex(read_register(abar, PI)).add("\n");
	debug::log(line.view());
}

// "ahci: port 0: QEMU HARDDISK, 65536 sectors", or that it didn't answer
void log_port(const std::uint32_t port, const AhciPort *started)
{
	TextLine line;
	line.add("ahci: port ").add_number(port).add(": ");
	if (started != nullptr) {
		line.add(started->model()).add(", ").add_number(started->sectors()).add(" sectors");
	} else {
		line.add("a disk, but it doesn't answer");
	}
	debug::log(line.add("\n").view());
}

} // namespace qos::storage::ahci::detail

namespace qos::storage::ahci {

std::uint32_t find_disks(AhciPort **ports, const std::uint32_t room)
{
	std::uint32_t found = 0;
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device) && found < room; ++index) {
		if (!detail::is_ahci(device)) {
			continue;
		}
		const auto abar = detail::enable(index, device);
		if (abar == 0) {
			continue;
		}
		detail::write_register(abar, GHC, (detail::read_register(abar, GHC) | GHC_AE) & ~GHC_IE);
		detail::log_controller(device, abar);

		const auto implemented = detail::read_register(abar, PI);
		for (std::uint32_t port = 0; port < MAX_PORTS && found < room; ++port) {
			const auto registers = abar + PORTS_OFFSET + port * PORT_SIZE;
			if ((implemented & (1u << port)) == 0 || !AhciPort::has_disk(registers)) {
				continue;
			}
			auto *disk = new AhciPort{registers};
			if (!disk->start()) {
				detail::log_port(port, nullptr);
				delete disk;	// its DMA memory stays allocated: rare
				continue;
			}
			detail::log_port(port, disk);
			ports[found++] = disk;
		}
	}
	return found;
}

} // namespace qos::storage::ahci
