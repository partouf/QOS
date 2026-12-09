#pragma once

// An xHCI controller (namespace usb::xhci): taken from the BIOS, reset and
// running, with a command ring, one event ring (interrupter 0, polled: no
// interrupts) and the device context array. The devices on it are
// devices.cpp's; this class only knows ports, slots, commands, doorbells
// and events.

#include "rings.h"

#include "qos/modules/pci.h"

#include <cstdint>
#include <optional>

namespace usb::xhci {

class Controller {
public:
	// Called for every transfer event that nobody waits for (an interrupt
	// endpoint's TD done)
	using TransferHandler = void (*)(Controller &controller, const Trb &event);

	// Take the controller (pci::device index, its Device) from the BIOS,
	// reset it and start it; number names it in logs and usb::Device.
	// False if it can't be used (it is left halted then)
	bool start(std::uint32_t pci_index, const pci::Device &device, std::uint8_t number, TransferHandler handler);

	std::uint8_t number() const { return number_; }
	std::uint32_t ports() const { return ports_; }	// numbered 1..ports()
	std::uint32_t context_size() const { return context_size_; }	// 32 or 64 bytes

	std::uint32_t port_status(std::uint32_t port) const;	// PORTSC
	bool is_usb3_port(std::uint32_t port) const;
	// Reset the port (a USB 2 port must be, to be enabled; a USB 3 port
	// enables itself); whether it is enabled afterwards
	bool reset_port(std::uint32_t port);
	// The ports whose status changed since the last call (bit port - 1;
	// ports above 32 aren't noted)
	std::uint32_t take_port_changes();

	struct Completion {
		std::uint32_t code;	// COMPLETION_SUCCESS, ...
		std::uint32_t slot;
	};
	// Run a command (its TRB without the cycle bit) and wait for it (1 s);
	// code 0 if it didn't complete
	Completion command(const Trb &trb);

	// Slot slot's output device context at physical (0: none)
	void set_device_context(std::uint32_t slot, std::uint32_t physical);

	// Tell the controller that the endpoint dci of slot has new TRBs
	void ring_doorbell(std::uint32_t slot, std::uint32_t dci);

	// Wait (up to milliseconds) for a transfer event of slot's endpoint
	// dci; events for others are handled meanwhile
	std::optional<Trb> wait_for_transfer(std::uint32_t slot, std::uint32_t dci, std::uint32_t milliseconds);

	// Handle every event waiting (the timer tick)
	void poll();

private:
	struct Awaited {
		std::uint32_t type;
		std::uint32_t slot;	// transfers
		std::uint32_t dci;
		std::uint32_t pointer;	// commands: the command's TRB
	};
	std::optional<Trb> wait_for(const Awaited &awaited, std::uint32_t milliseconds);
	bool is_awaited(const Trb &event, const Awaited &awaited) const;
	void dispatch(const Trb &event);
	void acknowledge_events();

	bool take_from_bios(std::uintptr_t first_capability);
	void find_port_protocols(std::uintptr_t first_capability);
	bool reset_controller();
	bool set_up_memory(std::uint32_t slots);

	std::uint32_t read_operational(std::uint32_t offset) const;
	void write_operational(std::uint32_t offset, std::uint32_t value);
	std::uint32_t read_runtime(std::uint32_t offset) const;
	void write_runtime(std::uint32_t offset, std::uint32_t value);

	std::uintptr_t registers_ = 0;	// BAR0 mapped
	std::uintptr_t operational_ = 0;
	std::uintptr_t runtime_ = 0;
	std::uintptr_t doorbells_ = 0;
	volatile std::uint64_t *device_contexts_ = nullptr;	// DCBAA
	ProducerRing commands_;
	EventRing events_;
	TransferHandler handler_ = nullptr;
	std::uint32_t ports_ = 0;
	std::uint32_t context_size_ = 32;
	std::uint32_t usb3_ports_[8] = {};	// bit per port, from the supported-protocol capabilities
	std::uint32_t port_changes_ = 0;
	std::uint8_t number_ = 0;
};

} // namespace usb::xhci
