#pragma once

// EHCI's registers, queue heads and transfer descriptors (sections 2 and 3)

#include <cstdint>

namespace usb::ehci {

// Capability registers (BAR 0)
constexpr std::uint32_t CAPLENGTH = 0x00;	// bits 0-7
constexpr std::uint32_t HCSPARAMS = 0x04;
constexpr std::uint32_t HCCPARAMS = 0x08;
constexpr std::uint32_t port_count(const std::uint32_t hcsparams) { return hcsparams & 0xF; }
// N_CC: its companion controllers (0: a hub of its own takes the slower devices)
constexpr std::uint32_t companion_count(const std::uint32_t hcsparams) { return (hcsparams >> 12) & 0xF; }
constexpr std::uint32_t bios_capability(const std::uint32_t hccparams) { return hccparams >> 8 & 0xFF; }	// in PCI configuration space

// Operational registers (BAR 0 + CAPLENGTH)
constexpr std::uint32_t USBCMD = 0x00;
constexpr std::uint32_t USBSTS = 0x04;
constexpr std::uint32_t USBINTR = 0x08;
constexpr std::uint32_t CTRLDSSEGMENT = 0x10;
constexpr std::uint32_t ASYNCLISTADDR = 0x18;
constexpr std::uint32_t CONFIGFLAG = 0x40;	// 1: the ports are this controller's, not its companions'
constexpr std::uint32_t PORTSC = 0x44;	// + 4 * (port - 1)

constexpr std::uint32_t CMD_RUN = 1u << 0;
constexpr std::uint32_t CMD_RESET = 1u << 1;
constexpr std::uint32_t CMD_QUEUES = 1u << 5;	// the asynchronous schedule
constexpr std::uint32_t CMD_EACH_MILLISECOND = 8u << 16;	// the interrupt threshold, as after a reset
constexpr std::uint32_t STS_HALTED = 1u << 12;
constexpr std::uint32_t STS_QUEUES = 1u << 15;

constexpr std::uint32_t PORT_CONNECTED = 1u << 0;
constexpr std::uint32_t PORT_ENABLED = 1u << 2;	// only after a reset, and only with high speed
constexpr std::uint32_t PORT_CHANGES = 1u << 1 | 1u << 3 | 1u << 5;	// write 1 to clear
constexpr std::uint32_t PORT_RESET = 1u << 8;
constexpr std::uint32_t PORT_LINES = 3u << 10;
constexpr std::uint32_t PORT_LINES_LOW_SPEED = 1u << 10;
constexpr std::uint32_t PORT_POWER = 1u << 12;
constexpr std::uint32_t PORT_OF_COMPANION = 1u << 13;

// The BIOS's hold (USBLEGSUP, USBLEGCTLSTS: PCI configuration space)
constexpr std::uint32_t CAP_LEGACY = 1;
constexpr std::uint32_t LEGACY_BIOS_OWNED = 1u << 16;
constexpr std::uint32_t LEGACY_OS_OWNED = 1u << 24;

// A link to the next of anything: its physical address, and
constexpr std::uint32_t LINK_END = 1u << 0;
constexpr std::uint32_t LINK_QUEUE = 1u << 1;	// a queue head

// A queue head's words; from QUEUE_NEXT on they are as a transfer's
enum QueueWord : std::uint32_t {
	QUEUE_LINK = 0,
	QUEUE_ENDPOINT = 1,
	QUEUE_SPLITS = 2,
	QUEUE_CURRENT = 3,
	QUEUE_NEXT = 4,
	QUEUE_ALTERNATE = 5,
	QUEUE_STATE = 6,
};
constexpr std::uint32_t ENDPOINT_HIGH_SPEED = 2u << 12;
constexpr std::uint32_t ENDPOINT_TOGGLE_IN_TRANSFER = 1u << 14;	// control endpoints
constexpr std::uint32_t ENDPOINT_FIRST_QUEUE = 1u << 15;
constexpr std::uint32_t ONE_PER_MICROFRAME = 1u << 30;	// in QUEUE_SPLITS

// A transfer's words
enum TransferWord : std::uint32_t {
	TRANSFER_NEXT = 0,
	TRANSFER_ALTERNATE = 1,	// where to go on after a short packet
	TRANSFER_STATE = 2,
	TRANSFER_PAGES = 3,	// five
};
constexpr std::uint32_t STATE_ACTIVE = 1u << 7;
constexpr std::uint32_t STATE_HALTED = 1u << 6;
constexpr std::uint32_t STATE_ERRORS = 1u << 5 | 1u << 4 | 1u << 3;	// buffer, babble, on the wire
constexpr std::uint32_t STATE_OUT = 0u << 8;
constexpr std::uint32_t STATE_IN = 1u << 8;
constexpr std::uint32_t STATE_SETUP = 2u << 8;
constexpr std::uint32_t STATE_THREE_TRIES = 3u << 10;
constexpr std::uint32_t STATE_TOGGLE = 1u << 31;
constexpr std::uint32_t state_bytes(const std::uint32_t bytes) { return bytes << 16; }
constexpr std::uint32_t bytes_left(const std::uint32_t state) { return state >> 16 & 0x7FFF; }

// With room for 64-bit addresses, which a controller that can them reads
// (left 0)
constexpr std::uint32_t QUEUE_WORDS = 32;	// 128 bytes
constexpr std::uint32_t TRANSFER_WORDS = 16;	// 64 bytes

} // namespace usb::ehci
