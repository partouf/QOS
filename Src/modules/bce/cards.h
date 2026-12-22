#pragma once
// The BCM5709/5716 ports (cards.cpp): found on PCI once, by find(), the
// firmware file read, each port started and added to the module netdev as
// "bce" and its number

#include <cstdint>

namespace bce::cards {

void find();
std::uint32_t count();

} // namespace bce::cards
