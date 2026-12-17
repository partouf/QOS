#include "hdmi.h"
#include "hdmi_packets.h"

#include "qos/spinlock.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace radeon::hdmi::detail {

namespace display = registers::display;
namespace output = registers::output;
namespace sound = registers::sound;

constinit qos::SpinLock lock;	// one switch at a time

// An output's registers
struct Output {
	const registers::Registers &registers;
	std::uint32_t offset;

	std::uint32_t read(const std::uint32_t which) const { return registers.read(which + offset); }
	void write(const std::uint32_t which, const std::uint32_t value) const { registers.write(which + offset, value); }
	void set(const std::uint32_t which, const std::uint32_t bits) const { write(which, read(which) | bits); }
	void clear(const std::uint32_t which, const std::uint32_t bits) const { write(which, read(which) & ~bits); }

	std::uint32_t mode() const { return (read(output::CONTROL) & output::CONTROL_MODE) >> output::CONTROL_MODE_SHIFT; }
	void set_mode(const std::uint32_t mode) const
	{
		write(output::CONTROL, (read(output::CONTROL) & ~output::CONTROL_MODE) | mode << output::CONTROL_MODE_SHIFT);
		write(output::IS_DVI, mode == output::MODE_DVI ? 1 : 0);
	}
};

// Calls do_it(output) with the one that sends the first display controller's
// picture over DVI or HDMI; NO_MODE if none does
template <typename DoIt>
Result with_output(const cards::Found &card, const DoIt do_it)
{
	for (const auto offset : output::OFFSETS) {
		const Output one{card.registers, offset};
		const auto control = one.read(output::CONTROL);
		if ((control & output::CONTROL_ON) != 0 && (control & output::CONTROL_SOURCE) == 0
			&& (one.mode() == output::MODE_DVI || one.mode() == output::MODE_HDMI)) {
			return do_it(one);
		}
	}
	return Result::NO_MODE;
}

const hdmi_packets::Signal *signal_of(const registers::Registers &registers)
{
	const auto columns = registers.read(display::COLUMNS_TOTAL) + 1;
	const auto rows = registers.read(display::ROWS_TOTAL) + 1;
	const auto found = std::ranges::find_if(hdmi_packets::SIGNALS,
		[&](const hdmi_packets::Signal &signal) { return signal.columns == columns && signal.rows == rows; });
	return found != std::end(hdmi_packets::SIGNALS) ? found : nullptr;
}

// The sound's clock, 24 MHz or a multiple, as a share of the picture's
void set_clock(const registers::Registers &registers, const std::uint32_t clock)
{
	constexpr std::uint32_t MULTIPLES = 7;
	std::uint32_t multiple = 0;	// as a power of two
	while (multiple < 3 && clock / 24000 >= 2u << multiple) {
		++multiple;
	}
	registers.write(sound::CLOCK_CONTROL, (registers.read(sound::CLOCK_CONTROL) & ~MULTIPLES) | multiple);
	registers.write(sound::CLOCK_SOURCE, 0);	// the first display controller's
	registers.write(sound::CLOCK_PHASE, 24000u << multiple);
	registers.write(sound::CLOCK_MODULE, clock);
}

// "AVI InfoFrame", about the picture, as the registers take it: 13 bytes
// from the second on, the first makes the sum of all of them, with the
// header's, 0
constexpr std::array<std::uint32_t, 4> picture_info(const std::uint8_t number)
{
	constexpr std::uint32_t TYPE = 0x82;
	constexpr std::uint32_t VERSION = 2;
	constexpr std::uint32_t LENGTH = 13;
	constexpr std::uint32_t SHAPE_FOLLOWS = 0x10;	// RGB
	constexpr std::uint32_t WIDE = 0x28;		// 16:9, the picture as well
	constexpr std::uint32_t FULL_RANGE = 0x08;	// 0 is black and 255 white, not 16 and 235
	const std::uint32_t sum = TYPE + VERSION + LENGTH + SHAPE_FOLLOWS + WIDE + FULL_RANGE + number;
	return {((0x100 - (sum & 0xFF)) & 0xFF) | SHAPE_FOLLOWS << 8 | WIDE << 16 | FULL_RANGE << 24, number, 0, VERSION << 24};
}
static_assert(picture_info(19)[0] == 0x0828101C);

void set_packets(const Output &one, const hdmi_packets::Signal &signal)
{
	one.write(output::GENERAL_PACKETS, 0x31);	// empty ones where needed, "general control" with every picture
	constexpr std::uint32_t CYCLES_SHIFT = 12;
	const auto set_sound_clock = [&one](const std::uint32_t which, const hdmi_packets::SoundClock clock) {
		one.write(which, clock.cycles << CYCLES_SHIFT);
		one.write(which + 4, clock.samples);
	};
	one.write(output::CLOCK_PACKETS, 0x1100);	// with these numbers, when needed
	set_sound_clock(output::CLOCK_32, hdmi_packets::at_32000(signal.clock));
	set_sound_clock(output::CLOCK_44, hdmi_packets::at_44100(signal.clock));
	set_sound_clock(output::CLOCK_48, hdmi_packets::at_48000(signal.clock));

	one.write(output::INFO_UPDATE, 1u << 7);	// the info about the sound follows the controller
	one.write(output::CHANNEL_LEFT, 1u << 20);	// the channels' numbers
	one.write(output::CHANNEL_RIGHT, 2u << 20);
	one.write(output::CHANNELS_OTHER, 0x00876543);
	one.write(output::SOUND_CHANNELS, 0xFF00);	// all may be sent
	one.write(output::SOUND_PACKETS, 3u << 16 | 1u << 4);	// at most 3 in a row, the usual delay
	one.set(output::SOUND_CONTROL, 1u << 11 | 1u << 26);	// start afresh after a pause, take the channels' numbers

	const auto info = picture_info(signal.number);
	for (std::uint32_t i = 0; i < info.size(); ++i) {
		one.write(output::PICTURE_INFO + i * 4, info[i]);
	}
	one.write(output::INFO_ROWS, (one.read(output::INFO_ROWS) & ~0x3Fu) | 2);	// in which row: not 0
}

} // namespace radeon::hdmi::detail

namespace radeon::hdmi {

Result sound_on(const cards::Found &card)
{
	namespace d = detail;
	const qos::SpinLock::Hold hold{d::lock};
	const auto *const signal = d::signal_of(card.registers);
	if (signal == nullptr) {
		return Result::NO_MODE;
	}
	return d::with_output(card, [&](const d::Output &one) {
		constexpr std::uint32_t MUTED = 1u << 0;
		constexpr std::uint32_t BOTH_INFOS = 0x33;	// about picture and sound, with every picture
		constexpr std::uint32_t SPEAKER_BITS = 0x7F;
		constexpr std::uint32_t LEFT_AND_RIGHT = 1;
		constexpr std::uint32_t OVER_HDMI = 1u << 16;
		constexpr std::uint32_t OVER_DISPLAYPORT = 1u << 17;
		one.set(registers::output::MUTE, MUTED);
		card.registers.write(registers::sound::SPEAKERS,
			(card.registers.read(registers::sound::SPEAKERS) & ~(SPEAKER_BITS | OVER_DISPLAYPORT)) | OVER_HDMI | LEFT_AND_RIGHT);
		d::set_clock(card.registers, signal->clock);
		d::set_packets(one, *signal);
		card.registers.write(registers::sound::ENABLE, card.registers.read(registers::sound::ENABLE) | registers::sound::ENABLED);
		one.set_mode(registers::output::MODE_HDMI);
		one.write(registers::output::INFO_PACKETS, BOTH_INFOS);
		one.set(registers::output::SOUND_CONTROL, registers::output::SOUND_SEND);
		one.clear(registers::output::MUTE, MUTED);
		return Result::DONE;
	});
}

Result sound_off(const cards::Found &card)
{
	namespace d = detail;
	const qos::SpinLock::Hold hold{d::lock};
	return d::with_output(card, [](const d::Output &one) {
		one.clear(registers::output::SOUND_CONTROL, registers::output::SOUND_SEND);
		one.write(registers::output::INFO_PACKETS, 0);
		one.write(registers::output::GENERAL_PACKETS, 0);
		one.set_mode(registers::output::MODE_DVI);
		return Result::DONE;
	});
}

} // namespace radeon::hdmi
