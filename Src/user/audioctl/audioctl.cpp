// audioctl: the volume of everything that is played and whether it is muted
// (the module hdaudio). "audioctl volume 50" sets it, "+10" and "-10" change
// it; "audioctl mute on" or "off"; several at once are fine. Then shows how
// it is. Exits with 2, and changes nothing, if an argument is wrong.
#include "qos/modules/hdaudio.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>

namespace audioctl::detail {

using namespace std::literals;

constexpr auto FULL = static_cast<std::int32_t>(hdaudio::FULL_VOLUME);

struct State {
	std::int32_t volume;
	bool is_muted;
};

// volume as word says: 0 to FULL, or with a sign so much more or less;
// nothing if it is neither
std::optional<std::int32_t> changed(const std::int32_t volume, std::string_view word)
{
	const bool is_change = word.starts_with('+') || word.starts_with('-');
	const bool is_less = word.starts_with('-');
	word.remove_prefix(is_change ? 1 : 0);
	std::uint32_t number = 0;
	const auto *const last = word.data() + word.size();
	const auto [end, error] = std::from_chars(word.data(), last, number);
	if (word.empty() || error != std::errc{} || end != last || number > hdaudio::FULL_VOLUME) {
		return std::nullopt;
	}
	const auto amount = static_cast<std::int32_t>(number);
	return is_change ? std::clamp(is_less ? volume - amount : volume + amount, 0, FULL) : amount;
}

// What the arguments make of state; nothing if one is wrong
std::optional<State> wanted(State state)
{
	const auto arguments = qos::runtime::arguments();
	for (std::size_t i = 0; i < arguments.size(); i += 2) {
		const std::string_view name = arguments[i];
		const std::string_view value = i + 1 < arguments.size() ? std::string_view{arguments[i + 1]} : ""sv;
		if (name == "volume"sv) {
			const auto volume = changed(state.volume, value);
			if (!volume) {
				return std::nullopt;
			}
			state.volume = *volume;
		} else if (name == "mute"sv && (value == "on"sv || value == "off"sv)) {
			state.is_muted = value == "on"sv;
		} else {
			return std::nullopt;
		}
	}
	return state;
}

} // namespace audioctl::detail

int main()
{
	const audioctl::detail::State now{static_cast<std::int32_t>(hdaudio::volume()), hdaudio::is_muted()};
	const auto state = audioctl::detail::wanted(now);
	if (!state) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: audioctl [volume 0-100 | +N | -N] [mute on | off]");
		return 2;
	}
	if (state->volume != now.volume) {	// the keyboard's keys may change it too
		hdaudio::set_volume(static_cast<std::uint32_t>(state->volume));
	}
	if (state->is_muted != now.is_muted) {
		hdaudio::set_muted(state->is_muted);
	}
	qos::runtime::println("volume {}\nmute {}", hdaudio::volume(), hdaudio::is_muted() ? "on" : "off");
	return 0;
}
