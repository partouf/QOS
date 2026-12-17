// An xHCI controller (see controller.h)
#include "controller.h"
#include "xhci_registers.h"

#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/modules/pci.h"
#include "qos/modules/uptime.h"
#include "qos/text_line.h"

#include <cstdint>
#include <optional>

namespace usb::xhci::detail {

constexpr std::uint32_t BAR0 = 0;
constexpr std::uint32_t BIOS_HANDOFF_MILLISECONDS = 1000;
constexpr std::uint32_t RESET_MILLISECONDS = 1000;
constexpr std::uint32_t COMMAND_MILLISECONDS = 1000;
constexpr std::uint32_t PORT_RESET_MILLISECONDS = 500;
// After the reset the devices on the ports are found anew: what real ports
// take before their status shows them
constexpr std::uint32_t PORTS_SETTLE_MILLISECONDS = 200;
constexpr std::uint32_t MAX_SCRATCHPADS = 512;	// what one page of pointers holds

std::uint32_t read32(const std::uintptr_t address)
{
	return *reinterpret_cast<volatile const std::uint32_t *>(address);
}

void write32(const std::uintptr_t address, const std::uint32_t value)
{
	*reinterpret_cast<volatile std::uint32_t *>(address) = value;
}

// A 64-bit register with a 32-bit address in it: low half, then high
void write64(const std::uintptr_t address, const std::uint32_t value)
{
	write32(address, value);
	write32(address + 4, 0);
}

bool has_passed(const std::uint32_t start, const std::uint32_t milliseconds)
{
	return uptime::milliseconds() - start >= milliseconds;
}

// Wait until (read32(address) & mask) == expected; false after milliseconds
bool wait_for_bits(const std::uintptr_t address, const std::uint32_t mask, const std::uint32_t expected,
	const std::uint32_t milliseconds)
{
	const auto start = uptime::milliseconds();
	while ((read32(address) & mask) != expected) {
		if (has_passed(start, milliseconds)) {
			return false;
		}
		asm volatile("pause");
	}
	return true;
}

void log(const std::uint8_t number, const std::string_view text)
{
	qos::TextLine line;
	debug::log(line.add("usb: xhci ").add_number(number).add(": ").add(text).add("\n").view());
}

} // namespace usb::xhci::detail

namespace usb::xhci {

std::uint32_t Controller::read_operational(const std::uint32_t offset) const
{
	return detail::read32(operational_ + offset);
}

void Controller::write_operational(const std::uint32_t offset, const std::uint32_t value)
{
	detail::write32(operational_ + offset, value);
}

std::uint32_t Controller::read_runtime(const std::uint32_t offset) const
{
	return detail::read32(runtime_ + offset);
}

void Controller::write_runtime(const std::uint32_t offset, const std::uint32_t value)
{
	detail::write32(runtime_ + offset, value);
}

bool Controller::start(const std::uint32_t pci_index, const pci::Device &device, const std::uint8_t number,
	const TransferHandler handler)
{
	number_ = number;
	handler_ = handler;
	pci::Bar bar;
	if (!pci::bar(pci_index, detail::BAR0, bar) || (bar.flags & pci::BAR_IO) != 0) {
		detail::log(number, "no memory BAR 0");
		return false;
	}
	registers_ = memory::map_device(static_cast<std::uint32_t>(bar.address), static_cast<std::uint32_t>(bar.address >> 32),
		static_cast<std::uint32_t>(bar.size));
	if (registers_ == 0) {
		detail::log(number, "BAR 0 can't be mapped (above 4GB?)");
		return false;
	}
	const auto command = pci::read(device.bus, device.slot, device.function, pci::COMMAND);
	pci::write(device.bus, device.slot, device.function, pci::COMMAND,
		(command & 0xFFFF) | pci::COMMAND_MEMORY | pci::COMMAND_BUS_MASTER | pci::COMMAND_NO_INTERRUPTS);

	const auto caplength = detail::read32(registers_ + CAPLENGTH);
	operational_ = registers_ + (caplength & 0xFF);
	runtime_ = registers_ + (detail::read32(registers_ + RTSOFF) & ~0x1Fu);
	doorbells_ = registers_ + (detail::read32(registers_ + DBOFF) & ~0x3u);
	const auto hcsparams1 = detail::read32(registers_ + HCSPARAMS1);
	const auto hccparams1 = detail::read32(registers_ + HCCPARAMS1);
	ports_ = max_ports(hcsparams1);
	context_size_ = (hccparams1 & HCC_64_BYTE_CONTEXTS) != 0 ? 64 : 32;
	const auto first_capability = extended_capabilities(hccparams1) != 0 ? registers_ + extended_capabilities(hccparams1) : 0;

	qos::TextLine line;
	line.add("usb: xhci ").add_number(number).add(" on PCI ").add_number(device.bus).add(":").add_number(device.slot)
		.add(".").add_number(device.function).add(" (").add_hex(static_cast<std::uint32_t>(device.vendor) << 16 | device.device)
		.add("), version ").add_hex(caplength >> 16).add(", ").add_number(max_slots(hcsparams1)).add(" slots, ")
		.add_number(ports_).add(" ports, ").add_number(scratchpads(detail::read32(registers_ + HCSPARAMS2)))
		.add(" scratchpads, contexts of ").add_number(context_size_).add("\n");
	debug::log(line.view());

	if (first_capability != 0 && !take_from_bios(first_capability)) {
		return false;
	}
	if (first_capability != 0) {
		find_port_protocols(first_capability);
	}
	if (!reset_controller() || !set_up_memory(max_slots(hcsparams1))) {
		return false;
	}
	write_operational(USBCMD, CMD_RUN);	// no interrupts (INTE 0): polled
	if (!detail::wait_for_bits(operational_ + USBSTS, STS_HALTED, 0, detail::RESET_MILLISECONDS)) {
		detail::log(number, "doesn't start");
		return false;
	}
	if ((hccparams1 & HCC_PORT_POWER) != 0) {
		for (std::uint32_t port = 1; port <= ports_; ++port) {
			const auto status = port_status(port);
			write_operational(PORTSC + (port - 1) * PORT_REGISTERS, (status & PORT_PRESERVE) | PORT_POWER);
		}
	}
	const auto started = uptime::milliseconds();
	while (!detail::has_passed(started, detail::PORTS_SETTLE_MILLISECONDS)) {
		asm volatile("pause");
	}
	return true;
}

// 4.22.1: set "OS owned", wait until the BIOS lets go, then switch its SMIs off
bool Controller::take_from_bios(const std::uintptr_t first_capability)
{
	for (auto capability = first_capability; capability != 0;) {
		const auto header = detail::read32(capability);
		if ((header & 0xFF) == CAP_LEGACY) {
			if ((header & LEGACY_BIOS_OWNED) != 0) {
				detail::write32(capability, header | LEGACY_OS_OWNED);
				if (!detail::wait_for_bits(capability, LEGACY_BIOS_OWNED, 0, detail::BIOS_HANDOFF_MILLISECONDS)) {
					detail::log(number_, "the BIOS doesn't let go of it");
					return false;
				}
				detail::log(number_, "taken from the BIOS");
			}
			const auto control = detail::read32(capability + 4);
			detail::write32(capability + 4, (control & ~LEGACY_SMI_ENABLES) | LEGACY_SMI_EVENTS);
		}
		const auto next = header >> 8 & 0xFF;
		capability = next != 0 ? capability + next * 4 : 0;
	}
	return true;
}

// 7.2: which ports are USB 3 ones
void Controller::find_port_protocols(const std::uintptr_t first_capability)
{
	for (auto capability = first_capability; capability != 0;) {
		const auto header = detail::read32(capability);
		if ((header & 0xFF) == CAP_PROTOCOL && (header >> 24) >= 3) {
			const auto placement = detail::read32(capability + 8);
			const auto first = placement & 0xFF;
			const auto count = placement >> 8 & 0xFF;
			for (auto port = first; port < first + count && port <= 255; ++port) {
				usb3_ports_[(port - 1) / 32] |= 1u << ((port - 1) % 32);
			}
		}
		const auto next = header >> 8 & 0xFF;
		capability = next != 0 ? capability + next * 4 : 0;
	}
}

// 4.2: halt it, reset it, wait until it is ready
bool Controller::reset_controller()
{
	write_operational(USBCMD, read_operational(USBCMD) & ~CMD_RUN);
	if (!detail::wait_for_bits(operational_ + USBSTS, STS_HALTED, STS_HALTED, detail::RESET_MILLISECONDS)) {
		detail::log(number_, "doesn't halt");
		return false;
	}
	write_operational(USBCMD, CMD_RESET);
	if (!detail::wait_for_bits(operational_ + USBCMD, CMD_RESET, 0, detail::RESET_MILLISECONDS)
		|| !detail::wait_for_bits(operational_ + USBSTS, STS_NOT_READY, 0, detail::RESET_MILLISECONDS)) {
		detail::log(number_, "doesn't come out of its reset");
		return false;
	}
	return true;
}

// The device context array (with the scratchpad buffers it may want), the
// command ring and the event ring
bool Controller::set_up_memory(const std::uint32_t slots)
{
	std::uint32_t array_physical = 0;
	const auto array = allocate_page(array_physical);
	if (array == 0 || !commands_.start() || !events_.start()) {
		detail::log(number_, "no DMA memory");
		return false;
	}
	device_contexts_ = reinterpret_cast<volatile std::uint64_t *>(array);
	const auto wanted = scratchpads(detail::read32(registers_ + HCSPARAMS2));
	if (wanted != 0) {
		if (wanted > detail::MAX_SCRATCHPADS || (read_operational(PAGESIZE) & 1) == 0) {
			detail::log(number_, "wants scratchpads it can't have");
			return false;
		}
		std::uint32_t pointers_physical = 0;
		const auto pointers = allocate_page(pointers_physical);
		for (std::uint32_t i = 0; pointers != 0 && i < wanted; ++i) {
			std::uint32_t buffer_physical = 0;
			if (allocate_page(buffer_physical) == 0) {
				detail::log(number_, "no memory for its scratchpads");
				return false;
			}
			reinterpret_cast<volatile std::uint64_t *>(pointers)[i] = buffer_physical;
		}
		if (pointers == 0) {
			detail::log(number_, "no memory for its scratchpads");
			return false;
		}
		device_contexts_[0] = pointers_physical;
	}
	write_operational(CONFIG, slots);
	detail::write64(operational_ + DCBAAP, array_physical);
	detail::write64(operational_ + CRCR, commands_.dequeue_pointer() | CRCR_CYCLE);
	write_runtime(IMOD, 0);
	write_runtime(IMAN, 1);	// IP cleared, IE 0
	write_runtime(ERSTSZ, 1);
	detail::write64(runtime_ + ERDP, events_.dequeue_pointer());
	detail::write64(runtime_ + ERSTBA, events_.segment_table());
	return true;
}

std::uint32_t Controller::port_status(const std::uint32_t port) const
{
	return read_operational(PORTSC + (port - 1) * PORT_REGISTERS);
}

bool Controller::is_usb3_port(const std::uint32_t port) const
{
	return port >= 1 && port <= 256 && (usb3_ports_[(port - 1) / 32] & 1u << ((port - 1) % 32)) != 0;
}

bool Controller::reset_port(const std::uint32_t port)
{
	const auto offset = PORTSC + (port - 1) * PORT_REGISTERS;
	const auto status = read_operational(offset);
	write_operational(offset, (status & PORT_PRESERVE) | PORT_CHANGES);	// old changes acknowledged
	write_operational(offset, (status & PORT_PRESERVE) | (is_usb3_port(port) ? PORT_WARM_RESET : PORT_RESET));
	const bool done = detail::wait_for_bits(operational_ + offset, PORT_RESET_CHANGE, PORT_RESET_CHANGE,
		detail::PORT_RESET_MILLISECONDS);
	const auto after = read_operational(offset);
	write_operational(offset, (after & PORT_PRESERVE) | PORT_CHANGES);
	return done && (after & PORT_ENABLED) != 0;
}

std::uint32_t Controller::take_port_changes()
{
	const qos::SpinLock::Hold hold{lock_};
	const auto changes = port_changes_;
	port_changes_ = 0;
	return changes;
}

Controller::Completion Controller::command(const Trb &trb)
{
	Waiter waiter{*this};
	{
		const qos::SpinLock::Hold hold{lock_};
		waiter.pointer_ = commands_.push(trb);
		detail::write32(doorbells_, 0);
	}
	const auto event = waiter.next(detail::COMMAND_MILLISECONDS);
	if (!event) {
		detail::log(number_, "a command didn't complete");
		return Completion{0, 0};
	}
	return Completion{completion_of(event->status), slot_of(event->control)};
}

void Controller::set_device_context(const std::uint32_t slot, const std::uint32_t physical)
{
	device_contexts_[slot] = physical;
}

void Controller::ring_doorbell(const std::uint32_t slot, const std::uint32_t dci)
{
	detail::write32(doorbells_ + slot * 4, dci);
}

Controller::Waiter::Waiter(Controller &controller, const std::uint32_t slot, const std::uint32_t dci)
	: controller_{controller}, type_{TRB_TRANSFER_EVENT}, slot_{slot}, dci_{dci}
{
	const qos::SpinLock::Hold hold{controller_.lock_};
	next_waiter_ = controller_.waiters_;
	controller_.waiters_ = this;
}

Controller::Waiter::Waiter(Controller &controller) : controller_{controller}, type_{TRB_COMMAND_COMPLETION}
{
	const qos::SpinLock::Hold hold{controller_.lock_};
	next_waiter_ = controller_.waiters_;
	controller_.waiters_ = this;
}

Controller::Waiter::~Waiter()
{
	const qos::SpinLock::Hold hold{controller_.lock_};
	auto **at = &controller_.waiters_;
	while (*at != this) {
		at = &(*at)->next_waiter_;
	}
	*at = next_waiter_;
}

bool Controller::Waiter::wants(const Trb &event) const
{
	if (type_of(event.control) != type_) {
		return false;
	}
	return type_ == TRB_COMMAND_COMPLETION ? event.parameter_low == pointer_
		: slot_of(event.control) == slot_ && endpoint_of(event.control) == dci_;
}

void Controller::Waiter::add(const Trb &event)
{
	if (count_ < MOST) {
		events_kept_[count_++] = event;
	}
}

std::optional<Trb> Controller::Waiter::next(const std::uint32_t milliseconds)
{
	constexpr std::uint32_t LOOKS_WITHOUT_REST = 20;
	constexpr std::uint32_t REST = 100;	// microseconds
	const auto start = uptime::milliseconds();
	for (std::uint32_t looks = 0;; ++looks) {
		controller_.poll();
		{
			const qos::SpinLock::Hold hold{controller_.lock_};
			if (count_ != 0) {
				const auto event = events_kept_[0];
				for (std::uint32_t i = 1; i < count_; ++i) {
					events_kept_[i - 1] = events_kept_[i];
				}
				--count_;
				return event;
			}
		}
		if (detail::has_passed(start, milliseconds)) {
			return std::nullopt;
		}
		if (looks < LOOKS_WITHOUT_REST) {
			asm volatile("pause");
		} else {
			uptime::nap(REST);
		}
	}
}

void Controller::dispatch(const Trb &event)
{
	for (auto *waiter = waiters_; waiter != nullptr; waiter = waiter->next_waiter_) {
		if (waiter->wants(event)) {
			waiter->add(event);
			return;
		}
	}
	switch (type_of(event.control)) {
	case TRB_TRANSFER_EVENT:
		if (handler_ != nullptr) {
			handler_(*this, event);
		}
		break;
	case TRB_PORT_STATUS_CHANGE: {
		const auto port = event.parameter_low >> 24;
		if (port >= 1 && port <= 32) {
			port_changes_ |= 1u << (port - 1);
		}
		break;
	}
	default:
		break;	// a command nobody waits for any more
	}
}

void Controller::acknowledge_events()
{
	detail::write64(runtime_ + ERDP, events_.dequeue_pointer() | ERDP_BUSY);
}

void Controller::poll()
{
	const qos::SpinLock::Hold hold{lock_};
	Trb event;
	bool any = false;
	while (events_.next(event)) {
		dispatch(event);
		any = true;
	}
	if (any) {
		acknowledge_events();
	}
}

} // namespace usb::xhci
