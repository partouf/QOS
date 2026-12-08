#pragma once
// The r8169 cards (cards.cpp): found on PCI once, by find(), each started,
// and added to the module netdev as "r8169" and its number

#include <cstdint>

namespace r8169::cards {

void find();
std::uint32_t count();

} // namespace r8169::cards
