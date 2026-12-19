#pragma once

// A network card, as the code above it sees one: it sends and receives
// whole Ethernet frames, nothing more. A driver (e1000, RTL8111, virtio,
// ...) implements it; what sits on top (ARP, IP, ...) uses only this, the
// way the file systems use storage::BlockDevice.
//
// A frame is what goes over the wire without the preamble and the checksum
// (the card adds and checks that): destination MAC, source MAC, EtherType,
// payload. Receiving polls (netstack reads the device); a card that sends
// an interrupt for what it receives (MSI: qos/modules/interrupts.h) makes
// the boot processor read it at once, one without is read at every tick
// and by whoever waits (is_polled). There is no delete
// through this interface, so it has no virtual destructor.
//
// No offloading: a driver keeps the card's IP/UDP/TCP checksum offloading
// (and VLAN stripping, segmentation) off. Frames go out with the checksums
// netstack wrote and come in as received; netstack checks and computes
// every checksum itself. Offloading needs a plan of its own first (what the
// device can do, said through this interface, and netstack using it).

#include <cstddef>
#include <cstdint>
#include <span>

namespace qos::net {

constexpr std::uint32_t MAC_SIZE = 6;
constexpr std::uint32_t HEADER_SIZE = 14;	// destination, source, EtherType
constexpr std::uint32_t MAX_PAYLOAD = 1500;	// standard Ethernet (no jumbo frames)
constexpr std::uint32_t MAX_FRAME = HEADER_SIZE + MAX_PAYLOAD;

struct MacAddress {
	std::uint8_t bytes[MAC_SIZE];

	friend constexpr bool operator==(const MacAddress &, const MacAddress &) = default;
};

constexpr MacAddress BROADCAST_MAC{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

class NetworkDevice {
public:
	virtual MacAddress mac_address() const = 0;
	virtual bool is_link_up() const = 0;

	// Whether it has no interrupt for what it receives: then whoever waits
	// for the network reads it too, in short rests
	virtual bool is_polled() const = 0;

	// Hand one frame (HEADER_SIZE to MAX_FRAME bytes) to the card; false
	// if it can't take it now (its queue is full) or the frame is too big
	virtual bool send(std::span<const std::byte> frame) = 0;

	// The oldest frame the card received, copied into buffer (MAX_FRAME
	// bytes fit any); its size, 0 if none is waiting. One that doesn't fit
	// is dropped.
	virtual std::uint32_t receive(std::span<std::byte> buffer) = 0;

protected:
	~NetworkDevice() = default;
};

} // namespace qos::net
