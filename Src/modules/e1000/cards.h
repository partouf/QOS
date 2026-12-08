#pragma once
// The e1000 cards (cards.cpp): found on PCI once, by find(), each started,
// and added to the module netdev as "e1000" and its number

#include <cstdint>

namespace e1000::cards {

void find();
std::uint32_t count();

} // namespace e1000::cards
