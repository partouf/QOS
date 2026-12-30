#pragma once

// The cards whose drivers told of them (display::add_card): which one draws
// the terminals, and sends the sound along
#include "qos/modules/display.h"

#include <cstdint>

namespace display::cards {

void add(const Card &card);
void add_hdmi_sound(const HdmiSound &sound);
bool show_terminals(std::uint32_t width, std::uint32_t height);
bool use_hdmi_sound();

} // namespace display::cards
