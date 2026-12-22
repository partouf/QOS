// An EHCI controller (see ehci.h)
#include "ehci.h"
#include "devices/devices.h"
#include "disk_interface.h"
#include "ehci_device.h"
#include "ehci_registers.h"
#include "rings.h"
#include "standard.h"
#include "storage/storage.h"

#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/modules/pci.h"
#include "qos/modules/uptime.h"
#include "qos/text_line.h"

#include <cstdint>
#include <cstring>

namespace usb::ehci::detail {

constexpr std::uint32_t BIOS_TIME = 1000;	// milliseconds, all of these
constexpr std::uint32_t RESET_TIME = 250;
constexpr std::uint32_t QUEUES_TIME = 100;
constexpr std::uint32_t PORT_RESET_TIME = 50;	// 7.1.7.5 of USB 2.0
constexpr std::uint32_t PORT_ENABLE_TIME = 20;
constexpr std::uint32_t RECOVERY_TIME = 20;

void wait(const std::uint32_t milliseconds)
{
	const auto start = uptime::milliseconds();
	while (uptime::milliseconds() - start < milliseconds) {
		asm volatile("pause");
	}
}

} // namespace usb::ehci::detail

namespace usb::ehci {

std::uint32_t Controller::read(const std::uint32_t offset) const
{
	return *reinterpret_cast<volatile const std::uint32_t *>(operational_ + offset);
}

void Controller::write(const std::uint32_t offset, const std::uint32_t value)
{
	*reinterpret_cast<volatile std::uint32_t *>(operational_ + offset) = value;
}

bool Controller::wait_for(const std::uint32_t offset, const std::uint32_t mask, const std::uint32_t expected,
	const std::uint32_t milliseconds) const
{
	const auto start = uptime::milliseconds();
	while ((read(offset) & mask) != expected) {
		if (uptime::milliseconds() - start >= milliseconds) {
			return false;
		}
		asm volatile("pause");
	}
	return true;
}

void Controller::log(const char *const text) const
{
	qos::TextLine line;
	debug::log(line.add("usb: ehci ").add_number(number_).add(": ").add(text).add("\n").view());
}

// 5.1: "OS owned" set, waited until the BIOS lets go, its SMIs off
bool Controller::take_from_bios(const pci::Device &device, const std::uint32_t capability)
{
	constexpr std::uint32_t FIRST_CAPABILITY = 0x40;	// below are PCI's own registers
	if (capability < FIRST_CAPABILITY) {
		return true;
	}
	const auto read_it = [&] { return pci::read(device.bus, device.slot, device.function, capability); };
	const auto legacy = read_it();
	if ((legacy & 0xFF) != CAP_LEGACY) {
		return true;
	}
	if ((legacy & LEGACY_BIOS_OWNED) != 0) {
		pci::write(device.bus, device.slot, device.function, capability, legacy | LEGACY_OS_OWNED);
		const auto start = uptime::milliseconds();
		while ((read_it() & LEGACY_BIOS_OWNED) != 0) {
			if (uptime::milliseconds() - start >= detail::BIOS_TIME) {
				log("the BIOS doesn't let go of it");
				return false;
			}
			asm volatile("pause");
		}
		log("taken from the BIOS");
	}
	pci::write(device.bus, device.slot, device.function, capability + 4, 0);
	return true;
}

bool Controller::start(const std::uint32_t pci_index, const pci::Device &device, const std::uint8_t number)
{
	number_ = number;
	pci::Bar bar;
	if (!pci::bar(pci_index, 0, bar) || (bar.flags & pci::BAR_IO) != 0) {
		return false;
	}
	const auto registers = memory::map_device(static_cast<std::uint32_t>(bar.address),
		static_cast<std::uint32_t>(bar.address >> 32), static_cast<std::uint32_t>(bar.size));
	if (registers == 0) {
		return false;
	}
	const auto capability_register = [registers](const std::uint32_t offset) {
		return *reinterpret_cast<volatile const std::uint32_t *>(registers + offset);
	};
	// Without companion controllers (Intel's chipsets from the 6 series on)
	// its own hub takes the slower devices, the keyboard among them: the
	// BIOS keeps it, and with it its keyboard (as a PS/2 one), untouched
	if (companion_count(capability_register(HCSPARAMS)) == 0) {
		log("no companion controllers: left to the BIOS (its keyboard through it)");
		return false;
	}
	const auto command = pci::read(device.bus, device.slot, device.function, pci::COMMAND);
	pci::write(device.bus, device.slot, device.function, pci::COMMAND,
		(command & 0xFFFF) | pci::COMMAND_MEMORY | pci::COMMAND_BUS_MASTER | pci::COMMAND_NO_INTERRUPTS);
	operational_ = registers + (capability_register(CAPLENGTH) & 0xFF);
	ports_ = port_count(capability_register(HCSPARAMS));
	if (!take_from_bios(device, bios_capability(capability_register(HCCPARAMS)))) {
		return false;
	}
	write(USBCMD, read(USBCMD) & ~(CMD_RUN | CMD_QUEUES));
	if (!wait_for(USBSTS, STS_HALTED, STS_HALTED, detail::RESET_TIME)) {
		log("doesn't halt");
		return false;
	}
	write(USBCMD, CMD_RESET);
	if (!wait_for(USBCMD, CMD_RESET, 0, detail::RESET_TIME)) {
		log("doesn't come out of its reset");
		return false;
	}
	std::uint32_t physical = 0;
	const auto page = xhci::allocate_page(physical);
	if (page == 0) {
		return false;
	}
	first_queue_ = reinterpret_cast<volatile std::uint32_t *>(page);
	first_queue_[QUEUE_LINK] = physical | LINK_QUEUE;	// round, to itself
	first_queue_[QUEUE_ENDPOINT] = ENDPOINT_FIRST_QUEUE | ENDPOINT_HIGH_SPEED;
	first_queue_[QUEUE_SPLITS] = ONE_PER_MICROFRAME;
	first_queue_[QUEUE_NEXT] = LINK_END;
	first_queue_[QUEUE_ALTERNATE] = LINK_END;
	first_queue_[QUEUE_STATE] = STATE_HALTED;

	write(USBINTR, 0);	// looked at, no interrupts
	write(CTRLDSSEGMENT, 0);
	write(ASYNCLISTADDR, physical);
	write(USBCMD, CMD_EACH_MILLISECOND | CMD_RUN);
	if (!wait_for(USBSTS, STS_HALTED, 0, detail::RESET_TIME) || !start_queues()) {
		log("doesn't start");
		return false;
	}
	write(CONFIGFLAG, 1);
	for (std::uint32_t port = 0; port < ports_; ++port) {
		write(PORTSC + port * 4, (read(PORTSC + port * 4) & ~PORT_CHANGES) | PORT_POWER);
	}
	qos::TextLine line;
	debug::log(line.add("usb: ehci ").add_number(number).add(" on PCI ").add_number(device.bus).add(":").add_number(device.slot)
		.add(".").add_number(device.function).add(", ").add_number(ports_).add(" ports\n").view());
	return true;
}

void Controller::add_queue(volatile std::uint32_t *const queue, const std::uint32_t physical)
{
	while (__atomic_exchange_n(&is_ring_taken_, 1, __ATOMIC_ACQUIRE) != 0) {
		asm volatile("pause");
	}
	queue[QUEUE_LINK] = first_queue_[QUEUE_LINK];
	asm volatile("" : : : "memory");
	first_queue_[QUEUE_LINK] = physical | LINK_QUEUE;
	__atomic_store_n(&is_ring_taken_, 0, __ATOMIC_RELEASE);
}

// The ring is taken from here until start_queues
bool Controller::stop_queues()
{
	constexpr std::uint32_t REST = 100;	// microseconds
	while (__atomic_exchange_n(&is_ring_taken_, 1, __ATOMIC_ACQUIRE) != 0) {
		uptime::nap(REST);
	}
	write(USBCMD, read(USBCMD) & ~CMD_QUEUES);
	return wait_for(USBSTS, STS_QUEUES, 0, detail::QUEUES_TIME);
}

bool Controller::start_queues()
{
	write(USBCMD, read(USBCMD) | CMD_QUEUES);
	const bool is_started = wait_for(USBSTS, STS_QUEUES, STS_QUEUES, detail::QUEUES_TIME);
	__atomic_store_n(&is_ring_taken_, 0, __ATOMIC_RELEASE);
	return is_started;
}

// Whether a device of high speed is on it, reset now. Any other goes to the
// companion controller (4.2.2)
bool Controller::reset_port(const std::uint32_t port)
{
	const auto offset = PORTSC + port * 4;
	const auto status = read(offset);
	if ((status & PORT_CONNECTED) == 0) {
		return false;
	}
	if ((status & PORT_LINES) != PORT_LINES_LOW_SPEED) {
		write(offset, (status & ~(PORT_CHANGES | PORT_ENABLED)) | PORT_RESET);
		detail::wait(detail::PORT_RESET_TIME);
		write(offset, read(offset) & ~(PORT_CHANGES | PORT_RESET));
		if (wait_for(offset, PORT_RESET | PORT_ENABLED, PORT_ENABLED, detail::PORT_ENABLE_TIME)) {
			detail::wait(detail::RECOVERY_TIME);
			return true;
		}
	}
	write(offset, (read(offset) & ~PORT_CHANGES) | PORT_OF_COMPANION);
	return false;
}

void Controller::attach_ports()
{
	for (std::uint32_t port = 0; port < ports_; ++port) {
		if (!reset_port(port)) {
			continue;
		}
		auto *const device = new Device;	// for good: the controller knows its queues
		const auto describe = [device](const std::uint8_t type, const std::uint16_t length) {
			return device->ask(standard::Setup{standard::DEVICE_TO_HOST, standard::GET_DESCRIPTOR,
				static_cast<std::uint16_t>(type << 8), 0, length});
		};
		standard::DeviceDescriptor descriptor;
		if (!device->start(*this) || !device->set_address(++last_address_)) {
			log("a device that takes no address");
			continue;
		}
		const auto answer = describe(standard::DESCRIPTOR_DEVICE, sizeof(descriptor));
		if (answer.size() != sizeof(descriptor)) {
			log("a device without a descriptor");
			continue;
		}
		memcpy(&descriptor, answer.data(), sizeof(descriptor));
		auto *const info = new usb::Device{};
		info->vendor = descriptor.vendor;
		info->product = descriptor.product;
		info->device_class = descriptor.device_class;
		info->subclass = descriptor.subclass;
		info->protocol = descriptor.protocol;
		info->speed = Speed::HIGH;
		info->controller = number_;
		info->slot = last_address_;
		info->root_port = static_cast<std::uint8_t>(port + 1);
		constexpr std::uint16_t MOST_CONFIGURATION = 1024;
		const auto configuration = describe(standard::DESCRIPTOR_CONFIGURATION, MOST_CONFIGURATION);
		info->interfaces = configuration.size() > 4 ? configuration[4] : 0;
		qos::TextLine line;
		debug::log(line.add("usb: ehci ").add_number(number_).add(" port ").add_number(port + 1).add(": device ")
			.add_hex(static_cast<std::uint32_t>(descriptor.vendor) << 16 | descriptor.product).add(", class ")
			.add_number(descriptor.device_class).add(", configuration of ").add_number(configuration.size()).add(" bytes\n").view());
		if (const auto disk = DiskInterface::find(configuration)) {
			if (device->configure(disk->out, disk->in, disk->configuration) && storage::add(*device, disk->number)) {
				info->flags |= DISK;
			}
		}
		devices::list(*info);
	}
}

} // namespace usb::ehci
