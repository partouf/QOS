#pragma once

// xHCI registers, TRBs and contexts (eXtensible Host Controller Interface
// for USB, revision 1.2; section numbers are the specification's)

#include <cstdint>

namespace usb::xhci {

// PCI: class 0x0C (serial bus), subclass 0x03 (USB), interface 0x30 (xHCI)
constexpr std::uint8_t PCI_CLASS = 0x0C;
constexpr std::uint8_t PCI_SUBCLASS = 0x03;
constexpr std::uint8_t PCI_INTERFACE = 0x30;

// Capability registers (5.3), from BAR0
constexpr std::uint32_t CAPLENGTH = 0x00;	// bits 0-7; HCIVERSION bits 16-31
constexpr std::uint32_t HCSPARAMS1 = 0x04;
constexpr std::uint32_t HCSPARAMS2 = 0x08;
constexpr std::uint32_t HCCPARAMS1 = 0x10;
constexpr std::uint32_t DBOFF = 0x14;
constexpr std::uint32_t RTSOFF = 0x18;

constexpr std::uint32_t max_slots(const std::uint32_t hcsparams1) { return hcsparams1 & 0xFF; }
constexpr std::uint32_t max_ports(const std::uint32_t hcsparams1) { return hcsparams1 >> 24; }
constexpr std::uint32_t scratchpads(const std::uint32_t hcsparams2)
{
	return ((hcsparams2 >> 21 & 0x1F) << 5) | (hcsparams2 >> 27 & 0x1F);
}
constexpr std::uint32_t HCC_64_BYTE_CONTEXTS = 1u << 2;	// CSZ
constexpr std::uint32_t HCC_PORT_POWER = 1u << 3;	// PPC: ports are powered by software
constexpr std::uint32_t extended_capabilities(const std::uint32_t hccparams1) { return (hccparams1 >> 16) * 4; }

// Operational registers (5.4), from BAR0 + CAPLENGTH
constexpr std::uint32_t USBCMD = 0x00;
constexpr std::uint32_t USBSTS = 0x04;
constexpr std::uint32_t PAGESIZE = 0x08;
constexpr std::uint32_t CRCR = 0x18;	// 64 bits
constexpr std::uint32_t DCBAAP = 0x30;	// 64 bits
constexpr std::uint32_t CONFIG = 0x38;
constexpr std::uint32_t PORTSC = 0x400;	// + 0x10 * (port - 1)
constexpr std::uint32_t PORT_REGISTERS = 0x10;

constexpr std::uint32_t CMD_RUN = 1u << 0;
constexpr std::uint32_t CMD_RESET = 1u << 1;

constexpr std::uint32_t STS_HALTED = 1u << 0;
constexpr std::uint32_t STS_HOST_ERROR = 1u << 2;
constexpr std::uint32_t STS_NOT_READY = 1u << 11;	// CNR

constexpr std::uint32_t CRCR_CYCLE = 1u << 0;

// PORTSC (5.4.8)
constexpr std::uint32_t PORT_CONNECTED = 1u << 0;	// CCS
constexpr std::uint32_t PORT_ENABLED = 1u << 1;		// PED (writing 1 disables it)
constexpr std::uint32_t PORT_RESET = 1u << 4;		// PR
constexpr std::uint32_t PORT_POWER = 1u << 9;		// PP
constexpr std::uint32_t port_speed(const std::uint32_t portsc) { return portsc >> 10 & 0xF; }
constexpr std::uint32_t PORT_CHANGES = 0x7Fu << 17;	// CSC PEC WRC OCC PRC PLC CEC: write 1 to clear
constexpr std::uint32_t PORT_RESET_CHANGE = 1u << 21;	// PRC
constexpr std::uint32_t PORT_WARM_RESET = 1u << 31;	// WPR (USB 3 ports)
// The bits that keep their value when written back as read: read-only ones
// and RWS ones (link state, power, indicators, wake enables); everything
// else (PED, the change bits, PR) is left 0 in a write that shouldn't touch it
constexpr std::uint32_t PORT_PRESERVE = (1u << 0) | (1u << 3) | (0xFu << 10) | (1u << 30)
	| (0xFu << 5) | (1u << 9) | (3u << 14) | (7u << 25);

// Runtime registers (5.5), from BAR0 + RTSOFF: interrupter 0
constexpr std::uint32_t IMAN = 0x20;
constexpr std::uint32_t IMOD = 0x24;
constexpr std::uint32_t ERSTSZ = 0x28;
constexpr std::uint32_t ERSTBA = 0x30;	// 64 bits
constexpr std::uint32_t ERDP = 0x38;	// 64 bits
constexpr std::uint32_t ERDP_BUSY = 1u << 3;	// EHB: write 1 to clear

// Extended capabilities (7)
constexpr std::uint32_t CAP_LEGACY = 1;		// USB Legacy Support (7.1)
constexpr std::uint32_t CAP_PROTOCOL = 2;	// Supported Protocol (7.2)
constexpr std::uint32_t LEGACY_BIOS_OWNED = 1u << 16;
constexpr std::uint32_t LEGACY_OS_OWNED = 1u << 24;
// USBLEGCTLSTS (7.1.2): the SMI enables to clear and the SMI events to
// acknowledge (as Linux does: its XHCI_LEGACY_DISABLE_SMI / _SMI_EVENTS)
constexpr std::uint32_t LEGACY_SMI_ENABLES = (0x7u << 1) | (0xFFu << 5) | (0x7u << 17);
constexpr std::uint32_t LEGACY_SMI_EVENTS = 0x7u << 29;

// Speeds in PORTSC and the slot context (default Protocol Speed IDs, 7.2.1)
constexpr std::uint32_t SPEED_FULL = 1;
constexpr std::uint32_t SPEED_LOW = 2;
constexpr std::uint32_t SPEED_HIGH = 3;
constexpr std::uint32_t SPEED_SUPER = 4;

// TRB types (6.4.6)
constexpr std::uint32_t TRB_NORMAL = 1;
constexpr std::uint32_t TRB_SETUP = 2;
constexpr std::uint32_t TRB_DATA = 3;
constexpr std::uint32_t TRB_STATUS = 4;
constexpr std::uint32_t TRB_LINK = 6;
constexpr std::uint32_t TRB_ENABLE_SLOT = 9;
constexpr std::uint32_t TRB_DISABLE_SLOT = 10;
constexpr std::uint32_t TRB_ADDRESS_DEVICE = 11;
constexpr std::uint32_t TRB_CONFIGURE_ENDPOINT = 12;
constexpr std::uint32_t TRB_EVALUATE_CONTEXT = 13;
constexpr std::uint32_t TRB_RESET_ENDPOINT = 14;
constexpr std::uint32_t TRB_STOP_ENDPOINT = 15;
constexpr std::uint32_t TRB_SET_DEQUEUE = 16;
constexpr std::uint32_t TRB_TRANSFER_EVENT = 32;
constexpr std::uint32_t TRB_COMMAND_COMPLETION = 33;
constexpr std::uint32_t TRB_PORT_STATUS_CHANGE = 34;

// TRB control word
constexpr std::uint32_t TRB_CYCLE = 1u << 0;
constexpr std::uint32_t TRB_TOGGLE_CYCLE = 1u << 1;	// link TRBs
constexpr std::uint32_t TRB_SHORT_PACKET = 1u << 2;	// ISP: an event on a short packet
constexpr std::uint32_t TRB_CHAIN = 1u << 4;
constexpr std::uint32_t TRB_COMPLETION = 1u << 5;	// IOC: an event when done
constexpr std::uint32_t TRB_IMMEDIATE = 1u << 6;	// IDT: the data is in the TRB (setup)
constexpr std::uint32_t TRB_IN = 1u << 16;		// data and status stages: device to host
constexpr std::uint32_t TRB_TRANSFER_NONE = 0u << 16;	// setup stage TRT
constexpr std::uint32_t TRB_TRANSFER_OUT = 2u << 16;
constexpr std::uint32_t TRB_TRANSFER_IN = 3u << 16;
constexpr std::uint32_t trb_type(const std::uint32_t type) { return type << 10; }
constexpr std::uint32_t type_of(const std::uint32_t control) { return control >> 10 & 0x3F; }
constexpr std::uint32_t trb_slot(const std::uint32_t slot) { return slot << 24; }
constexpr std::uint32_t slot_of(const std::uint32_t control) { return control >> 24; }
constexpr std::uint32_t trb_endpoint(const std::uint32_t dci) { return dci << 16; }
constexpr std::uint32_t endpoint_of(const std::uint32_t control) { return control >> 16 & 0x1F; }
constexpr std::uint32_t completion_of(const std::uint32_t status) { return status >> 24; }
constexpr std::uint32_t residual_of(const std::uint32_t status) { return status & 0xFFFFFF; }

// Completion codes (6.4.5)
constexpr std::uint32_t COMPLETION_SUCCESS = 1;
constexpr std::uint32_t COMPLETION_TRANSACTION_ERROR = 4;
constexpr std::uint32_t COMPLETION_STALL = 6;
constexpr std::uint32_t COMPLETION_SHORT_PACKET = 13;
constexpr std::uint32_t COMPLETION_STOPPED = 26;

// Endpoint types in the endpoint context (6.2.3)
constexpr std::uint32_t ENDPOINT_CONTROL = 4;
constexpr std::uint32_t ENDPOINT_BULK_OUT = 2;
constexpr std::uint32_t ENDPOINT_INTERRUPT_IN = 7;
constexpr std::uint32_t ENDPOINT_BULK_IN = 6;

// The device context index (DCI) of an endpoint other than 0 (whose DCI is
// 1, EP0_DCI): endpoint number * 2, + 1 for IN
constexpr std::uint32_t EP0_DCI = 1;
constexpr std::uint32_t dci_of(const std::uint8_t endpoint_address)
{
	return (endpoint_address & 0xF) * 2 + ((endpoint_address & 0x80) != 0 ? 1 : 0);
}

} // namespace usb::xhci
