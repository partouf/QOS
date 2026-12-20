// Playing a film (see player.h)
#include "player.h"

#include "qos/modules/display.h"
#include "qos/runtime/print.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <string>
#include <vector>

namespace g19d::player::detail {

constexpr std::string_view LINUX = "bin/linux";
constexpr std::string_view PLAYER = "/data/bin/mplayer";

} // namespace g19d::player::detail

namespace g19d::player {

bool Player::play(std::string path)
{
	path_ = std::move(path);
	std::vector<std::string> words{std::string{detail::PLAYER}, "-really-quiet", "-vo", "fbdev", "-geometry", "50%:50%"};
	if (display::Info screen; display::info(screen)) {
		// as large as fits on the screen, its shape kept; fast bilinear
		// scaling (the E-350: 624x352 to 1280x722 at some 36 a second)
		words.insert(words.end(), {"-vf", "dsize=" + std::to_string(screen.width) + ":" + std::to_string(screen.height) + ":0,scale=0:0", "-sws", "1"});
	}
	words.push_back(path_);
	const std::vector<std::string_view> arguments{words.begin(), words.end()};
	const auto started = qos::runtime::run(detail::LINUX, arguments, qos::run::Sharing::ALLOWED);
	if (!started) {
		qos::runtime::println(qos::runtime::stream::err(), "g19d: {}: {}", detail::PLAYER, qos::runtime::describe(started.error()));
		return false;
	}
	program_ = *started;
	shown_before_ = channels::shown();
	const auto own = channels::terminal_of(channels::OUT);
	if (own != channels::Terminal::NONE) {
		static_cast<void>(channels::show(own));
	}
	qos::runtime::println("g19d: playing {}", path_);
	return true;
}

bool Player::is_playing()
{
	if (!program_) {
		return false;
	}
	if (qos::runtime::status(*program_).status == qos::run::Status::RUNNING) {
		return true;
	}
	program_.reset();
	give_screen_back();
	return false;
}

void Player::stop()
{
	if (program_) {
		static_cast<void>(qos::runtime::end(*program_));
	}
}

void Player::give_screen_back()
{
	if (channels::shown() == channels::terminal_of(channels::OUT)) {	// unless someone chose another meanwhile
		static_cast<void>(channels::show(shown_before_));
	}
}

} // namespace g19d::player
