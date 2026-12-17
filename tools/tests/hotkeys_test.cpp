// Host test of etc/hotkeys.conf (Src/modules/hotkeys): built with the host
// compiler, the module's file unchanged (tools/tests/run.sh).
#include "settings.h"

#include "qos/config_reader.h"
#include "qos/modules/keyboard.h"

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace settings = hotkeys::settings;
using settings::Action;
using Hotkeys = std::vector<settings::Hotkey>;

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

void means(const std::string_view text, const Hotkeys &hotkeys)
{
	qos::config::Reader file{text};
	check(settings::read_hotkeys(file) == hotkeys && file.problems().empty(), text);
}

void is_wrong(const std::string_view line)
{
	qos::config::Reader file{line};
	check(settings::read_hotkeys(file).empty() && file.problems().size() == 1, line);
}

} // namespace

int main()
{
	namespace special = keyboard::special;
	namespace key = keyboard::key;
	means("volume_up volume +5", {{special::VOLUME_UP, Action::VOLUME, 5}});
	means("\tvolume_down   volume -10 # quieter\r\n", {{special::VOLUME_DOWN, Action::VOLUME, -10}});
	means("mute mute", {{special::MUTE, Action::MUTE, 0}});
	means("play_pause key space", {{special::PLAY_PAUSE, Action::KEY, key::SPACE}});
	means("next key q", {{special::NEXT, Action::KEY, 0x14}});
	means("stop key 0", {{special::STOP, Action::KEY, key::DIGIT_0}});
	means("stop key 9", {{special::STOP, Action::KEY, 0x26}});
	means("0x192 terminal 0", {{0x192, Action::TERMINAL, 0}});
	means("previous terminal 7", {{special::PREVIOUS, Action::TERMINAL, 7}});
	means("mute mute\nstop key q\nmute key m\n", {{special::STOP, Action::KEY, 0x14}, {special::MUTE, Action::KEY, 0x10}});
	for (const auto line : {"loud volume 5", "0x0 mute", "0x10000 mute", "0x mute", "mute", "mute shout", "mute volume",
			"mute volume +-5", "mute volume 101", "mute key", "mute key F13", "mute terminal 8", "mute mute now"}) {
		is_wrong(line);
	}
	std::printf("hotkeys: %d checks, %d failed\n", checks, failed);
	return failed;
}
