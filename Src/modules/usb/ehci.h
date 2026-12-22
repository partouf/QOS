#pragma once

// An EHCI controller (namespace usb::ehci; "Enhanced Host Controller
// Interface" 1.0): USB 2 at its high speed, as chipsets had it before xHCI.
// Only what disks on its own ports need: control and bulk transfers, one
// after the other, looked at until they are done; no interrupts, no
// interrupt endpoints, no hubs. Slower devices on its ports (a keyboard) are
// left to its companion controllers, and so to the BIOS; a controller
// without companions (its own hub takes them) is left to the BIOS whole.

#include "qos/modules/pci.h"

#include <cstdint>

namespace usb::ehci {

constexpr std::uint8_t PCI_INTERFACE = 0x20;	// class and subclass as xHCI's

class Controller {
public:
	// Take it from the BIOS, reset it and start it, its ports with power;
	// number names it in logs and usb::Device. False if it can't be used
	bool start(std::uint32_t pci_index, const pci::Device &device, std::uint8_t number);

	// The devices on its ports, SETTLE milliseconds after start() at the
	// earliest: disks go to storage.cpp, each of high speed into the list
	// (devices::list)
	static constexpr std::uint32_t SETTLE = 150;
	void attach_ports();

	// For Device (ehci_device.h)
	std::uint8_t number() const { return number_; }
	// queue, a queue head at physical, into the ring the controller goes
	// round in; for good
	void add_queue(volatile std::uint32_t *queue, std::uint32_t physical);
	// The controller off that ring while queues are put right, and on again;
	// false if it doesn't listen
	bool stop_queues();
	bool start_queues();

private:
	bool take_from_bios(const pci::Device &device, std::uint32_t capability);
	bool reset_port(std::uint32_t port);
	std::uint32_t read(std::uint32_t offset) const;
	void write(std::uint32_t offset, std::uint32_t value);
	bool wait_for(std::uint32_t offset, std::uint32_t mask, std::uint32_t expected, std::uint32_t milliseconds) const;
	void log(const char *text) const;

	std::uintptr_t operational_ = 0;
	std::uint32_t ports_ = 0;
	std::uint8_t number_ = 0;
	std::uint8_t last_address_ = 0;
	volatile std::uint32_t *first_queue_ = nullptr;	// an empty one, where the ring begins
	std::uint32_t is_ring_taken_ = 0;	// the lock for changing the ring or stopping it
};

} // namespace usb::ehci
