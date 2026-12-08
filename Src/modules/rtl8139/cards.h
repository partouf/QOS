#pragma once
// The rtl8139 cards (cards.cpp): found on PCI once, by find(), each started,
// and added to the module netdev as "rtl8139" and its number

#include <cstdint>

namespace rtl8139::cards {

void find();
std::uint32_t count();

} // namespace rtl8139::cards
