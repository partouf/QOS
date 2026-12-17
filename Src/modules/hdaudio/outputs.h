#pragma once
// What there is to play on, and the samples that wait for each: a buffer the
// controller goes round in all the time. What it has played is made silent
// behind it, so without new samples there is silence, not the old ones again.

#include "qos/modules/hdaudio.h"

#include <cstdint>
#include <span>

namespace hdaudio::outputs {

// Find the controllers and set their sound chips up; false if their samples
// can't be looked after
bool init();

bool describe(std::uint32_t index, Output &output);
bool choose(std::uint32_t index);
std::uint32_t write(std::uint32_t index, std::span<const char> samples);	// as hdaudio::write
std::uint32_t waiting(std::uint32_t index);

// Of every output, also for the samples that wait
void set_loudness(std::uint32_t volume, bool is_muted);
std::uint32_t volume();
bool is_muted();

} // namespace hdaudio::outputs
