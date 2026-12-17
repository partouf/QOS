// Host test of etc/hotkeys.conf's lines (Src/modules/hotkeys): built with the
// host compiler, the module's file unchanged (tools/tests/run.sh).
#include "settings.h"

#include "qos/modules/keyboard.h"

#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>

namespace {

namespace settings = hotkeys::settings;
using settings::Action;
using settings::Error;

int checks = 0;
int failed = 0;

void check(const bool ok, const std::string_view what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %.*s\n", static_cast<int>(what.size()), what.data());
	}
}

void means(const std::string_view line, const settings::Hotkey hotkey)
{
	const auto result = settings::read_line(line);
	check(result && *result && **result == hotkey, line);
}

void is_wrong(const std::string_view line, const Error error)
{
	const auto result = settings::read_line(line);
	check(!result && result.error() == error, line);
}

} // namespace

int main()
{
	namespace special = keyboard::special;
	namespace key = keyboard::key;
	means("volume_up volume +5", {special::VOLUME_UP, Action::VOLUME, 5});
	means("\tvolume_down   volume -10 # quieter\r", {special::VOLUME_DOWN, Action::VOLUME, -10});
	means("mute mute", {special::MUTE, Action::MUTE, 0});
	means("play_pause key space", {special::PLAY_PAUSE, Action::KEY, key::SPACE});
	means("next key q", {special::NEXT, Action::KEY, 0x14});
	means("stop key 0", {special::STOP, Action::KEY, key::DIGIT_0});
	means("stop key 9", {special::STOP, Action::KEY, 0x26});
	means("0x192 terminal 0", {0x192, Action::TERMINAL, 0});
	means("previous terminal 7", {special::PREVIOUS, Action::TERMINAL, 7});
	for (const auto line : {"", "  \t", "# mute mute"}) {
		const auto result = settings::read_line(line);
		check(result && !*result, "blank or comment");
	}
	is_wrong("loud volume 5", Error::UNKNOWN_KEY);
	is_wrong("0x0 mute", Error::UNKNOWN_KEY);
	is_wrong("0x10000 mute", Error::UNKNOWN_KEY);
	is_wrong("0x mute", Error::UNKNOWN_KEY);
	is_wrong("mute", Error::UNKNOWN_ACTION);
	is_wrong("mute shout", Error::UNKNOWN_ACTION);
	is_wrong("mute volume", Error::BAD_AMOUNT);
	is_wrong("mute volume +-5", Error::BAD_AMOUNT);
	is_wrong("mute volume 101", Error::BAD_AMOUNT);
	is_wrong("mute key", Error::BAD_AMOUNT);
	is_wrong("mute key F13", Error::BAD_AMOUNT);
	is_wrong("mute terminal 8", Error::BAD_AMOUNT);
	is_wrong("mute mute now", Error::UNEXPECTED_WORD);

	std::ifstream file{"Src/hotkeys.conf"};
	int hotkeys = 0;
	for (std::string line; std::getline(file, line);) {
		const auto result = settings::read_line(line);
		check(result.has_value(), line);
		hotkeys += result && *result ? 1 : 0;
	}
	check(hotkeys == 6, "Src/hotkeys.conf: 6 hotkeys");
	std::printf("hotkeys: %d checks, %d failed\n", checks, failed);
	return failed;
}
