// /dev/dsp (sound.h). What the program writes is changed into what hdaudio
// plays, 48000 a second, 16 bits, left and right: between two of its samples
// a straight line. Whole numbers only: a system call keeps the x87 and SSE.
#include <cstdint>
#include <span>

namespace hdaudio {	// weak: a machine without the device may lack the module
[[gnu::weak]] bool output(std::uint32_t index, std::span<char> out);
[[gnu::weak]] std::uint32_t write(std::uint32_t index, std::span<const char> samples);
[[gnu::weak]] std::uint32_t waiting(std::uint32_t index);
}

#include "sound.h"

#include "qos/modules/hdaudio.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/records.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <span>

namespace linux_layer::sound::detail {

// ioctls
constexpr std::uint32_t RESET = 0x5000;
constexpr std::uint32_t SYNC = 0x5001;
constexpr std::uint32_t SPEED = 0xC0045002;
constexpr std::uint32_t STEREO = 0xC0045003;
constexpr std::uint32_t BLOCK_SIZE = 0xC0045004;
constexpr std::uint32_t FORMAT = 0xC0045005;
constexpr std::uint32_t CHANNELS = 0xC0045006;
constexpr std::uint32_t POST = 0x5008;
constexpr std::uint32_t FRAGMENT = 0xC004500A;
constexpr std::uint32_t FORMATS = 0x8004500B;
constexpr std::uint32_t ROOM = 0x8010500C;
constexpr std::uint32_t DONT_WAIT = 0x500E;
constexpr std::uint32_t CAPABILITIES = 0x8004500F;
constexpr std::uint32_t DELAY = 0x80045017;

constexpr std::int32_t UNSIGNED_8 = 0x08;	// AFMT_U8
constexpr std::int32_t SIGNED_16 = 0x10;	// AFMT_S16_LE

constexpr std::uint32_t PLAYED_RATE = 48000;
constexpr std::uint32_t PLAYED_PAIR = 4;	// bytes
constexpr std::uint32_t WAITS_AT_MOST = 60 * 1024;	// bytes in hdaudio
constexpr std::uint32_t BLOCK = 1024;		// the program's bytes, as it is told
constexpr std::uint32_t REST_MICROSECONDS = 3000;

struct Pair {
	std::int32_t left, right;
};

struct Settings {
	std::uint32_t rate = 8000;
	std::uint32_t channels = 1;
	std::int32_t format = UNSIGNED_8;

	std::uint32_t bytes() const { return channels * (format == SIGNED_16 ? 2 : 1); }	// of a pair
};

Settings settings;
// Where the next played sample is between the last two of the program's: in
// 1 / PLAYED_RATE of their distance
std::uint32_t between;
Pair before;

// struct audio_buf_info
struct Room {
	std::int32_t blocks, all_blocks, block_bytes, bytes;
};

// So many bytes of hdaudio's, in the program's
std::uint32_t to_programs(const std::uint32_t played)
{
	return static_cast<std::uint32_t>(std::uint64_t{played / PLAYED_PAIR} * settings.rate / PLAYED_RATE) * settings.bytes();
}

std::uint32_t waiting() { return to_programs(hdaudio::waiting(hdaudio::CHOSEN)); }

Pair pair_at(const std::byte *const samples)
{
	const auto one = [samples](const std::uint32_t channel) -> std::int32_t {
		if (settings.format == UNSIGNED_8) {
			return (std::to_integer<std::int32_t>(samples[channel]) - 128) * 256;
		}
		return static_cast<std::int16_t>(std::to_integer<std::uint32_t>(samples[channel * 2])
			| std::to_integer<std::uint32_t>(samples[channel * 2 + 1]) << 8);
	};
	return settings.channels == 1 ? Pair{one(0), one(0)} : Pair{one(0), one(1)};
}

// All of it to hdaudio; false if another program plays there
bool play(std::span<const std::int16_t> samples)
{
	std::span<const char> left{reinterpret_cast<const char *>(samples.data()), samples.size_bytes()};
	while (!left.empty()) {
		const auto taken = hdaudio::write(hdaudio::CHOSEN, left);
		if (taken == hdaudio::FAILED) {
			return false;
		}
		left = left.subspan(taken);
		if (!left.empty()) {
			qos::runtime::rest(REST_MICROSECONDS);
		}
	}
	return true;
}

// Until everything written is played
void finish()
{
	while (hdaudio::waiting(hdaudio::CHOSEN) != 0) {
		qos::runtime::rest(REST_MICROSECONDS);
	}
}

} // namespace linux_layer::sound::detail

namespace linux_layer::sound {

std::int32_t start()
{
	hdaudio::Output output;
	if (!qos::runtime::has_module("hdaudio") || !hdaudio::output(0, output)) {
		return -ENODEV;
	}
	detail::settings = {};
	detail::between = 0;
	detail::before = {};
	return 0;
}

std::int32_t control(const std::uint32_t request, void *const argument)
{
	namespace d = detail;
	auto &settings = d::settings;
	auto &number = *static_cast<std::int32_t *>(argument);
	switch (request) {
	case d::RESET:	// what waits is played: a third of a second at most
	case d::POST:
	case d::DONT_WAIT:
	case d::FRAGMENT:
		return 0;
	case d::SYNC:
		d::finish();
		return 0;
	case d::SPEED:
		settings.rate = static_cast<std::uint32_t>(std::clamp(number, 4000, 192000));
		number = static_cast<std::int32_t>(settings.rate);
		return 0;
	case d::STEREO:
		settings.channels = number != 0 ? 2 : 1;
		number = settings.channels == 2 ? 1 : 0;
		return 0;
	case d::CHANNELS:
		settings.channels = number >= 2 ? 2 : 1;
		number = static_cast<std::int32_t>(settings.channels);
		return 0;
	case d::FORMAT:
		if (number != 0) {	// 0 only asks
			settings.format = number == d::UNSIGNED_8 ? d::UNSIGNED_8 : d::SIGNED_16;
		}
		number = settings.format;
		return 0;
	case d::FORMATS:
		number = d::UNSIGNED_8 | d::SIGNED_16;
		return 0;
	case d::BLOCK_SIZE:
		number = d::BLOCK;
		return 0;
	case d::CAPABILITIES:
		number = 0;
		return 0;
	case d::DELAY:
		number = static_cast<std::int32_t>(d::waiting());
		return 0;
	case d::ROOM: {
		const auto all = d::to_programs(d::WAITS_AT_MOST) / d::BLOCK;
		const auto used = (d::waiting() + d::BLOCK - 1) / d::BLOCK;
		const auto free = static_cast<std::int32_t>(all > used ? all - used : 0);
		*static_cast<d::Room *>(argument) = {free, static_cast<std::int32_t>(all), d::BLOCK, free * static_cast<std::int32_t>(d::BLOCK)};
		return 0;
	}
	default:
		return -EINVAL;
	}
}

std::int32_t write(const void *const samples, const std::uint32_t size)
{
	namespace d = detail;
	const auto &settings = d::settings;
	const auto *const bytes = static_cast<const std::byte *>(samples);
	std::array<std::int16_t, 2048> played;
	std::size_t count = 0;
	const auto rate = static_cast<std::int32_t>(d::PLAYED_RATE);
	for (std::uint32_t at = 0; at + settings.bytes() <= size; at += settings.bytes()) {
		const auto now = d::pair_at(bytes + at);
		for (; d::between < d::PLAYED_RATE; d::between += settings.rate) {
			// at most 65535 apart, and 48000 steps: 32 bits are too few
			const auto part = static_cast<std::int64_t>(d::between);
			const auto mixed = [part, rate](const std::int32_t from, const std::int32_t to) {
				return static_cast<std::int16_t>(from + static_cast<std::int32_t>((to - from) * part / rate));
			};
			played[count++] = mixed(d::before.left, now.left);
			played[count++] = mixed(d::before.right, now.right);
			if (count == played.size()) {
				if (!d::play(played)) {
					return -EBUSY;
				}
				count = 0;
			}
		}
		d::between -= d::PLAYED_RATE;
		d::before = now;
	}
	return d::play({played.data(), count}) ? static_cast<std::int32_t>(size) : -EBUSY;
}

} // namespace linux_layer::sound
