#include "codec.h"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace hdaudio::codec::detail {

// Commands with 8 bits of data
constexpr std::uint32_t GET_PARAMETER = 0xF00;
constexpr std::uint32_t GET_CONNECTION = 0xF02;
constexpr std::uint32_t GET_DEFAULTS = 0xF1C;	// of a pin: what the board's maker wired to it
constexpr std::uint32_t SET_CONNECTION = 0x701;
constexpr std::uint32_t SET_POWER = 0x705;	// 0: on
constexpr std::uint32_t SET_STREAM = 0x706;	// the stream in bits 4-7, its first channel in 0-3
constexpr std::uint32_t SET_PIN = 0x707;
constexpr std::uint32_t PIN_OUT = 0x40;
constexpr std::uint32_t PIN_HEADPHONES = 0x80;
constexpr std::uint32_t SET_AMPLIFIER_POWER = 0x70C;	// an amplifier behind a pin
constexpr std::uint32_t AMPLIFIER_ON = 0x02;
constexpr std::uint32_t SET_DIGITAL = 0x70D;
constexpr std::uint32_t DIGITAL_ON = 0x01;
constexpr std::uint32_t SET_CHANNELS = 0x72D;	// of an HDMI converter, less one
// with 16 bits
constexpr std::uint32_t SET_FORMAT = 0x2;
constexpr std::uint32_t SET_GAIN = 0x3;
constexpr std::uint32_t GAIN_OUT = 1u << 15;
constexpr std::uint32_t GAIN_IN = 1u << 14;
constexpr std::uint32_t GAIN_BOTH_SIDES = 3u << 12;

// Parameters
constexpr std::uint32_t ID = 0x00;
constexpr std::uint32_t PARTS = 0x04;		// the first in bits 16-23, how many in 0-7
constexpr std::uint32_t GROUP_KIND = 0x05;
constexpr std::uint32_t GROUP_SOUND = 0x01;
constexpr std::uint32_t CAPABILITIES = 0x09;
constexpr std::uint32_t HAS_GAIN_IN = 1u << 1;
constexpr std::uint32_t HAS_GAIN_OUT = 1u << 2;
constexpr std::uint32_t HAS_OWN_GAIN = 1u << 3;	// its gain parameters are its own, not the group's
constexpr std::uint32_t IS_DIGITAL = 1u << 9;
constexpr std::uint32_t PIN_CAPABILITIES = 0x0C;
constexpr std::uint32_t PIN_CAN_HEADPHONES = 1u << 3;
constexpr std::uint32_t PIN_CAN_PLAY = 1u << 4;
constexpr std::uint32_t PIN_IS_HDMI = 1u << 7;
constexpr std::uint32_t PIN_HAS_AMPLIFIER = 1u << 16;
constexpr std::uint32_t CONNECTIONS = 0x0E;
constexpr std::uint32_t GAIN_OF_OUT = 0x12;	// 0 dB in bits 0-6

// Kinds of widgets (CAPABILITIES, bits 20-23)
constexpr std::uint32_t CONVERTER = 0;
constexpr std::uint32_t MIXER = 2;
constexpr std::uint32_t PIN = 4;

constexpr std::uint32_t MOST_CONNECTIONS = 32;
constexpr std::uint32_t MOST_STEPS = 5;		// from a pin to a converter

class Codec {
public:
	Codec(Controller &controller, const std::uint32_t address) : controller_{controller}, address_{address} {}

	std::uint32_t ask(const std::uint32_t widget, const std::uint32_t command, const std::uint32_t data) const
	{
		return controller_.ask(address_ << 28 | widget << 20 | command << 8 | data).value_or(0);
	}
	std::uint32_t parameter(const std::uint32_t widget, const std::uint32_t which) const
	{
		return ask(widget, GET_PARAMETER, which);
	}
	void set16(const std::uint32_t widget, const std::uint32_t command, const std::uint32_t data) const
	{
		static_cast<void>(controller_.ask(address_ << 28 | widget << 20 | command << 16 | data));
	}

private:
	Controller &controller_;
	std::uint32_t address_;
};

std::uint32_t kind_of(const std::uint32_t capabilities) { return capabilities >> 20 & 0xF; }

// The widgets one listens to, into list: how many. A list gives them four
// at a time; one with its top bit set means "up to this one".
std::uint32_t connections_of(const Codec &codec, const std::uint32_t widget, std::uint32_t (&list)[MOST_CONNECTIONS])
{
	constexpr std::uint32_t IS_LONG = 0x80;
	const auto length = codec.parameter(widget, CONNECTIONS);
	if ((length & IS_LONG) != 0) {	// with 16 bits each: more than 127 widgets
		return 0;
	}
	std::uint32_t count = 0;
	std::uint32_t four = 0;
	for (std::uint32_t i = 0; i < length; ++i) {
		if (i % 4 == 0) {
			four = codec.ask(widget, GET_CONNECTION, i);
		}
		const auto entry = four >> i % 4 * 8 & 0xFF;
		const auto last = entry & 0x7F;
		for (auto one = (entry & 0x80) != 0 && count != 0 ? list[count - 1] + 1 : last; one <= last && count < MOST_CONNECTIONS; ++one) {
			list[count++] = one;
		}
	}
	return count;
}

// A widget loud: its output, and input index of a mixer
void make_loud(const Codec &codec, const std::uint32_t group, const std::uint32_t widget, const std::uint32_t index)
{
	const auto capabilities = codec.parameter(widget, CAPABILITIES);
	if ((capabilities & HAS_GAIN_OUT) != 0) {
		const auto gain = codec.parameter((capabilities & HAS_OWN_GAIN) != 0 ? widget : group, GAIN_OF_OUT) & 0x7F;
		codec.set16(widget, SET_GAIN, GAIN_OUT | GAIN_BOTH_SIDES | gain);
	}
	if ((capabilities & HAS_GAIN_IN) != 0 && kind_of(capabilities) != PIN) {
		constexpr std::uint32_t GAIN_OF_IN = 0x0D;
		const auto gain = codec.parameter((capabilities & HAS_OWN_GAIN) != 0 ? widget : group, GAIN_OF_IN) & 0x7F;
		codec.set16(widget, SET_GAIN, GAIN_IN | GAIN_BOTH_SIDES | index << 8 | gain);
	}
}

// From widget to a converter, which then plays the stream, everything on the
// way switched to it and loud; false if none can be reached
bool connect(const Codec &codec, const std::uint32_t group, const std::uint32_t widget, const std::uint32_t steps)
{
	const auto capabilities = codec.parameter(widget, CAPABILITIES);
	codec.ask(widget, SET_POWER, 0);
	if (kind_of(capabilities) == CONVERTER) {
		codec.set16(widget, SET_FORMAT, FORMAT);
		codec.ask(widget, SET_STREAM, Controller::STREAM << 4);
		if ((capabilities & IS_DIGITAL) != 0) {
			codec.ask(widget, SET_DIGITAL, DIGITAL_ON);
			codec.ask(widget, SET_CHANNELS, 1);
		}
		make_loud(codec, group, widget, 0);
		return true;
	}
	if (steps == MOST_STEPS) {
		return false;
	}
	std::uint32_t list[MOST_CONNECTIONS];
	const auto count = connections_of(codec, widget, list);
	for (std::uint32_t i = 0; i < count; ++i) {
		const auto kind = kind_of(codec.parameter(list[i], CAPABILITIES));
		if (kind == PIN || !connect(codec, group, list[i], steps + 1)) {
			continue;
		}
		if (count > 1 && kind_of(capabilities) != MIXER) {	// a mixer takes all of them
			codec.ask(widget, SET_CONNECTION, i);
		}
		make_loud(codec, group, widget, i);
		return true;
	}
	return false;
}

// Whether the board's maker wired something to a pin that plays
bool is_wired(const std::uint32_t defaults)
{
	constexpr std::uint32_t NOTHING = 1;		// bits 30-31
	constexpr std::uint32_t LINE_OUT = 0x0;		// bits 20-23: what it is
	constexpr std::uint32_t HEADPHONES = 0x2;	// with the speaker, 1, between them
	constexpr std::uint32_t DIGITAL_OTHER = 0x5;	// HDMI and the like
	const auto what = defaults >> 20 & 0xF;
	static_assert(LINE_OUT == 0);
	return defaults >> 30 != NOTHING && (what <= HEADPHONES || what == DIGITAL_OTHER);
}

} // namespace hdaudio::codec::detail

namespace hdaudio::codec {

Found set_up(Controller &controller, const std::uint32_t address)
{
	namespace d = detail;
	constexpr std::uint32_t ROOT = 0;
	const d::Codec codec{controller, address};
	Found found{codec.parameter(ROOT, d::ID), Kind::JACKS, 0};
	const auto groups = codec.parameter(ROOT, d::PARTS);
	for (std::uint32_t g = 0; g < (groups & 0xFF); ++g) {
		const auto group = (groups >> 16 & 0xFF) + g;
		if ((codec.parameter(group, d::GROUP_KIND) & 0xFF) != d::GROUP_SOUND) {
			continue;
		}
		codec.ask(group, d::SET_POWER, 0);
		const auto widgets = codec.parameter(group, d::PARTS);
		for (std::uint32_t w = 0; w < (widgets & 0xFF); ++w) {
			const auto widget = (widgets >> 16 & 0xFF) + w;
			const auto capabilities = codec.parameter(widget, d::CAPABILITIES);
			if (d::kind_of(capabilities) != d::PIN) {
				continue;
			}
			const auto can = codec.parameter(widget, d::PIN_CAPABILITIES);
			if ((can & d::PIN_CAN_PLAY) == 0 || !d::is_wired(codec.ask(widget, d::GET_DEFAULTS, 0))
				|| ((capabilities & d::IS_DIGITAL) != 0 && (can & d::PIN_IS_HDMI) == 0)
				|| !d::connect(codec, group, widget, 0)) {
				continue;
			}
			codec.ask(widget, d::SET_PIN, d::PIN_OUT | ((can & d::PIN_CAN_HEADPHONES) != 0 ? d::PIN_HEADPHONES : 0));
			if ((can & d::PIN_HAS_AMPLIFIER) != 0) {
				codec.ask(widget, d::SET_AMPLIFIER_POWER, d::AMPLIFIER_ON);
			}
			found.kind = (can & d::PIN_IS_HDMI) != 0 ? Kind::HDMI : Kind::JACKS;
			++found.ways;
		}
	}
	return found;
}

} // namespace hdaudio::codec
