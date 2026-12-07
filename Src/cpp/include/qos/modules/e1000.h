#pragma once

// The interface of the module e1000 (Src/modules/e1000/e1000_module.cpp):
// the driver of Intel's 8254x/82574 Gigabit Ethernet cards (QEMU's e1000
// and e1000e), every one it finds on PCI: cards 0 to count() - 1, in the
// order pci lists them, each separately. Inside the module each is a
// qos::net::NetworkDevice; these exports are that interface for other
// modules. Plain C++: it needs nothing from QOS. Modules only (raw frames
// are not for programs).
//
//   for (std::uint32_t card = 0; card < e1000::count(); ++card) {
//       char mac[6];
//       e1000::mac_address(card, mac);
//   }
//   e1000::send(0, frame);			// a whole Ethernet frame
//   char buffer[1514];
//   const auto size = e1000::receive(0, buffer);	// 0: nothing waiting

#include <cstdint>
#include <span>

namespace e1000 {

// e1000::count() -> how many cards the driver runs
std::uint32_t count();

// e1000::mac_address(card, out) -> that card's MAC address in out
// (exactly 6 bytes); false if there is no such card
bool mac_address(std::uint32_t card, std::span<char> out);

// e1000::is_link_up(card) -> whether the card has a link (false if there
// is no such card)
bool is_link_up(std::uint32_t card);

// e1000::send(card, frame) -> whether the card took the frame (14 to 1514
// bytes: destination, source, EtherType, payload; it adds the checksum)
bool send(std::uint32_t card, std::span<const char> frame);

// e1000::receive(card, buffer) -> the size of the oldest frame the card
// received, copied into buffer (1514 bytes fit any); 0 if none is waiting
std::uint32_t receive(std::uint32_t card, std::span<char> buffer);

} // namespace e1000
