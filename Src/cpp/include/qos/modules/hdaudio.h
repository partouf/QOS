#pragma once

// The interface of the module hdaudio (Src/modules/hdaudio/): sound through
// Intel's HD Audio controllers, which the machine's own sound is (jacks) and
// a GPU's, for HDMI (Docs/Sound.md). Plain C++: it needs nothing from QOS.
//
// Samples are 16 bits, signed, left and right after each other, 48000 pairs
// a second: 192000 bytes.

#include <cstdint>
#include <span>

namespace hdaudio {

constexpr std::uint32_t BYTES_PER_SECOND = 48000 * 2 * 2;

enum class Kind : std::uint8_t {
	JACKS = 0,	// every jack and speaker that is wired
	HDMI = 1,	// with the picture; the GPU's module has to send it along
};

struct Output {
	std::uint16_t vendor;	// of the PCI device
	std::uint16_t device;
	std::uint32_t codec;	// the sound chip behind it: vendor and device
	Kind kind;
	std::uint8_t ways;	// how many jacks or screens it plays on
	std::uint8_t reserved[2];
};
static_assert(sizeof(Output) == 12);

// hdaudio::output(index, out) -> fills an Output (out exactly
// sizeof(Output) bytes) for the index-th; false past the last. Call the
// overload below.
[[nodiscard]] bool output(std::uint32_t index, std::span<char> out);

[[nodiscard]] inline bool output(const std::uint32_t index, Output &output)
{
	return hdaudio::output(index, std::span<char>{reinterpret_cast<char *>(&output), sizeof(output)});
}

constexpr std::uint32_t FAILED = 0xFFFFFFFF;

// Instead of an output's index: the one that was chosen (choose), at first
// the first with jacks
constexpr std::uint32_t CHOSEN = 0xFFFFFFFF;

// hdaudio::choose(index) -> whether there is such an output, which is then
// CHOSEN. Only for modules and programs of clearances 0 to 2.
[[nodiscard]] bool choose(std::uint32_t index);

// hdaudio::write(index, samples) -> how many bytes were taken to be played
// on that output after what was written before: fewer than given, perhaps
// 0, if about a third of a second waits already (rest, then write the
// others). FAILED: no such output, or another program plays on it (until it
// ends). Nothing written: silence.
std::uint32_t write(std::uint32_t index, std::span<const char> samples);

// hdaudio::waiting(index) -> how many bytes written there aren't played yet
std::uint32_t waiting(std::uint32_t index);

// The volume of everything that is played, whoever plays it, 0 to
// FULL_VOLUME (as it is written; at first). The samples are made quieter, as
// not every output has a volume of its own (HDMI); also those that wait, so
// it is heard at once. Half is about half as loud: a quarter of the height.
constexpr std::uint32_t FULL_VOLUME = 100;

// hdaudio::set_volume(volume): more than FULL_VOLUME is that.
// hdaudio::set_muted(is_muted): silence, the volume is kept.
void set_volume(std::uint32_t volume);
[[nodiscard]] std::uint32_t volume();
void set_muted(bool is_muted);
[[nodiscard]] bool is_muted();

} // namespace hdaudio
