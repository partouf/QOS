#pragma once
// A sound chip (codec) behind a controller: a net of small parts (widgets):
// converters that turn a stream into sound, mixers, and pins, the jacks.
// Here: every pin that can play, connected to a converter, loud.
#include "controller.h"

#include "qos/modules/hdaudio.h"

#include <cstdint>

namespace hdaudio::codec {

// 48000 pairs a second, 16 bits, two channels
constexpr std::uint16_t FORMAT = 0x0011;

struct Found {
	std::uint32_t id;	// vendor and device
	Kind kind;
	std::uint32_t ways;	// pins that play; 0: it can't play
};

// Connect codec address's pins to the controller's STREAM
Found set_up(Controller &controller, std::uint32_t address);

} // namespace hdaudio::codec
