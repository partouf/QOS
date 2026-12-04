// The 8254 as a stopwatch (see qos/kernel/pit.h)
#include "qos/kernel/pit.h"
#include "qos/io.h"

#include <cstdint>

// Internal to this file
namespace qos::pit::detail {

constexpr std::uint16_t CHANNEL_2 = 0x42;
constexpr std::uint16_t MODE = 0x43;
constexpr std::uint16_t SPEAKER = 0x61;		// the channel 2 gate and output, the speaker

constexpr std::uint8_t MODE_CHANNEL_2_ONE_SHOT = 0xB0;	// channel 2, low then high byte, mode 0, binary
constexpr std::uint8_t SPEAKER_GATE_2 = 1u << 0;	// channel 2 counts while set
constexpr std::uint8_t SPEAKER_ON = 1u << 1;
constexpr std::uint8_t SPEAKER_OUT_2 = 1u << 5;		// channel 2's output: set when the countdown is done

} // namespace qos::pit::detail

using namespace qos::pit::detail;

namespace qos::pit {

QOS_CALL void start_countdown(const std::uint16_t count)
{
	const std::uint8_t speaker = inb(SPEAKER) & ~(SPEAKER_GATE_2 | SPEAKER_ON);
	outb(SPEAKER, speaker);	// gate low: holds the count
	outb(MODE, MODE_CHANNEL_2_ONE_SHOT);
	outb(CHANNEL_2, static_cast<std::uint8_t>(count));
	outb(CHANNEL_2, static_cast<std::uint8_t>(count >> 8));
	outb(SPEAKER, speaker | SPEAKER_GATE_2);	// go
}

QOS_CALL bool countdown_done()
{
	return (inb(SPEAKER) & SPEAKER_OUT_2) != 0;
}

} // namespace qos::pit
