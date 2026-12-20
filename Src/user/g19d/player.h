#pragma once

// Playing a film (namespace g19d::player): mplayer (data/bin/mplayer,
// through bin/linux) on the daemon's own terminal, which is brought onto
// the screen while it plays, the film as large as fits; the one that was
// there comes back afterwards.

#include "qos/modules/channels.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace g19d::player {

class Player {
public:
	// Started; false if mplayer wouldn't start (why: in the daemon's output)
	bool play(std::string path);
	// Whether it still plays; once it ended, the screen as it was before
	bool is_playing();
	void stop();
	std::string_view name() const { return path_; }

private:
	void give_screen_back();

	std::optional<std::uint32_t> program_;
	std::string path_;
	channels::Terminal shown_before_{};
};

} // namespace g19d::player
