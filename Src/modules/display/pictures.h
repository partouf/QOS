#pragma once
// The programs' pictures: kept in kernel memory, brought to the screen from
// the boot processor's loop

#include <cstdint>
#include <span>

namespace display::pictures {

// Start bringing them to the screen; false if that can't be
bool init();

// display::write and show, for the calling program
std::uint32_t write(std::uint32_t offset, std::span<const char> pixels);
void show();

} // namespace display::pictures
