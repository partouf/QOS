#pragma once

// USB's own definitions (USB 2.0 chapter 9, HID 1.11, the hub class in
// chapter 11): requests and descriptors

#include <cstdint>

namespace usb::standard {

// A SETUP packet (9.3)
struct Setup {
	std::uint8_t request_type;
	std::uint8_t request;
	std::uint16_t value;
	std::uint16_t index;
	std::uint16_t length;
};
static_assert(sizeof(Setup) == 8);

// bmRequestType
constexpr std::uint8_t DEVICE_TO_HOST = 0x80;
constexpr std::uint8_t TYPE_CLASS = 0x20;
constexpr std::uint8_t TO_INTERFACE = 0x01;
constexpr std::uint8_t TO_OTHER = 0x03;	// a hub's port

// Standard requests
constexpr std::uint8_t GET_STATUS = 0;
constexpr std::uint8_t CLEAR_FEATURE = 1;
constexpr std::uint8_t SET_FEATURE = 3;
constexpr std::uint8_t GET_DESCRIPTOR = 6;
constexpr std::uint8_t SET_CONFIGURATION = 9;

// Descriptor types
constexpr std::uint8_t DESCRIPTOR_DEVICE = 1;
constexpr std::uint8_t DESCRIPTOR_CONFIGURATION = 2;
constexpr std::uint8_t DESCRIPTOR_INTERFACE = 4;
constexpr std::uint8_t DESCRIPTOR_ENDPOINT = 5;
constexpr std::uint8_t DESCRIPTOR_HUB = 0x29;
constexpr std::uint8_t DESCRIPTOR_HID_REPORT = 0x22;	// asked of the interface

struct DeviceDescriptor {
	std::uint8_t length;
	std::uint8_t type;
	std::uint16_t usb_version;
	std::uint8_t device_class;
	std::uint8_t subclass;
	std::uint8_t protocol;
	std::uint8_t max_packet_0;
	std::uint16_t vendor;
	std::uint16_t product;
	std::uint16_t device_version;
	std::uint8_t manufacturer;
	std::uint8_t product_name;
	std::uint8_t serial_number;
	std::uint8_t configurations;
} __attribute__((packed));
static_assert(sizeof(DeviceDescriptor) == 18);

struct ConfigurationDescriptor {
	std::uint8_t length;
	std::uint8_t type;
	std::uint16_t total_length;
	std::uint8_t interfaces;
	std::uint8_t value;
	std::uint8_t name;
	std::uint8_t attributes;
	std::uint8_t max_power;
} __attribute__((packed));
static_assert(sizeof(ConfigurationDescriptor) == 9);

struct InterfaceDescriptor {
	std::uint8_t length;
	std::uint8_t type;
	std::uint8_t number;
	std::uint8_t alternate;
	std::uint8_t endpoints;
	std::uint8_t interface_class;
	std::uint8_t subclass;
	std::uint8_t protocol;
	std::uint8_t name;
} __attribute__((packed));
static_assert(sizeof(InterfaceDescriptor) == 9);

struct EndpointDescriptor {
	std::uint8_t length;
	std::uint8_t type;
	std::uint8_t address;		// bit 7: IN
	std::uint8_t attributes;	// bits 0-1: 0 control, 1 isochronous, 2 bulk, 3 interrupt
	std::uint16_t max_packet;	// bits 0-10; bits 11-12: extra transactions (high speed)
	std::uint8_t interval;
} __attribute__((packed));
static_assert(sizeof(EndpointDescriptor) == 7);

constexpr std::uint8_t ENDPOINT_IN = 0x80;
constexpr std::uint8_t TRANSFER_INTERRUPT = 3;
constexpr std::uint8_t TRANSFER_BULK = 2;

// Classes
constexpr std::uint8_t CLASS_HID = 3;
constexpr std::uint8_t CLASS_STORAGE = 8;
constexpr std::uint8_t CLASS_HUB = 9;
constexpr std::uint8_t STORAGE_SUBCLASS_SCSI = 6;
constexpr std::uint8_t STORAGE_PROTOCOL_BULK_ONLY = 0x50;
constexpr std::uint8_t HID_SUBCLASS_BOOT = 1;
constexpr std::uint8_t HID_PROTOCOL_KEYBOARD = 1;

// HID class requests (HID 1.11, 7.2)
constexpr std::uint8_t HID_SET_REPORT = 0x09;
constexpr std::uint16_t HID_OUTPUT_REPORT = 2 << 8;	// SET_REPORT's value: the output report, without an id
constexpr std::uint8_t HID_SET_IDLE = 0x0A;
constexpr std::uint8_t HID_SET_PROTOCOL = 0x0B;
constexpr std::uint16_t HID_BOOT_PROTOCOL = 0;
constexpr std::uint16_t HID_REPORT_PROTOCOL = 1;

// The boot keyboard's report (HID 1.11, appendix B.1)
constexpr std::uint32_t BOOT_REPORT_BYTES = 8;	// modifiers, reserved, 6 keys
constexpr std::uint8_t ROLLOVER = 0x01;		// in every key place: too many keys held
constexpr std::uint8_t FIRST_MODIFIER_KEY = 0xE0;	// modifier bit n is usage 0xE0 + n

// The hub class (11.23, 11.24)
struct HubDescriptor {
	std::uint8_t length;
	std::uint8_t type;
	std::uint8_t ports;
	std::uint16_t characteristics;	// bits 5-6: TT think time
	std::uint8_t power_on_to_good;	// in 2 ms units
	std::uint8_t control_current;
	std::uint8_t removable[8];	// and more, by port count
} __attribute__((packed));

constexpr std::uint16_t HUB_PORT_POWER = 8;	// features
constexpr std::uint16_t HUB_PORT_RESET = 4;
constexpr std::uint16_t HUB_C_PORT_CONNECTION = 16;
constexpr std::uint16_t HUB_C_PORT_ENABLE = 17;
constexpr std::uint16_t HUB_C_PORT_RESET = 20;
// wPortStatus and wPortChange (11.24.2.7)
constexpr std::uint16_t HUB_PORT_CONNECTED = 1u << 0;
constexpr std::uint16_t HUB_PORT_ENABLED = 1u << 1;
constexpr std::uint16_t HUB_PORT_LOW_SPEED = 1u << 9;
constexpr std::uint16_t HUB_PORT_HIGH_SPEED = 1u << 10;
constexpr std::uint16_t HUB_CHANGE_RESET = 1u << 4;
constexpr std::uint8_t HUB_PROTOCOL_MULTI_TT = 2;	// device protocol of a high-speed hub with a TT per port

} // namespace usb::standard
