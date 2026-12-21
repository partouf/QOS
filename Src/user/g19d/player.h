#pragma once

// Playing a film (namespace g19d::player): mplayer (data/bin/mplayer,
// through bin/linux) on the daemon's own terminal, which is brought onto
// the screen while it plays; the one that was there comes back afterwards.
// The film as large as fits, or zoomed: covering the screen, what sticks
// out cut off. mplayer can't change that while it plays, so zooming starts
// it again where it was: it takes commands from one stream
// (COMMANDS, its -input file) and answers on another (ANSWERS, its
// standard output); its errors and its keys stay on the terminal.

#include "qos/modules/channels.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace g19d::player {

// The streams' names, a number added for each start: the ones before
// stay until fs has seen the mplayer that had them end
constexpr std::string_view COMMANDS = "streams/g19d-commands-";
constexpr std::string_view ANSWERS = "streams/g19d-answers-";

class Player {
public:
	// Started, from the start; false if mplayer wouldn't start (why: in the
	// daemon's output)
	bool play(std::string path);
	// Whether it still plays; once it ended, the screen as it was before
	bool is_playing();
	void stop();
	// Started again where it is, zoomed or not as it wasn't; false if it
	// doesn't play or didn't say where it is
	bool switch_zoom();
	std::string_view name() const { return path_; }
	bool is_zoomed() const { return is_zoomed_; }

private:
	bool start(std::string_view from_seconds);
	void take_answers();
	void close_streams();
	void give_screen_back();

	std::optional<std::uint32_t> program_;
	std::string path_;
	bool is_zoomed_ = false;	// kept for the next film
	std::string position_;	// the last ANS_TIME_POSITION, in seconds
	std::string answers_;	// what came and isn't a whole line yet
	bool has_streams_ = false;
	std::uint32_t starts_ = 0;	// for the streams' names
	std::string commands_;	// this start's streams
	std::string answers_path_;
	channels::Terminal shown_before_{};
};

} // namespace g19d::player
