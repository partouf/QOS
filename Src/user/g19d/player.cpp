// Playing a film (see player.h)
#include "player.h"

#include "qos/modules/display.h"
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <string>
#include <vector>

namespace g19d::player::detail {

constexpr std::string_view LINUX = "bin/linux";
constexpr std::string_view PLAYER = "/data/bin/mplayer";
constexpr std::string_view POSITION = "ANS_TIME_POSITION=";
constexpr std::uint32_t REST = 10000;	// microseconds, waiting for an answer or an end
constexpr std::uint32_t MOST_WAITS = 200;	// 2 s

constexpr auto WRITER = static_cast<std::uint32_t>(fs::StreamEnd::WRITER);
constexpr auto READER = static_cast<std::uint32_t>(fs::StreamEnd::READER);

std::string number(const std::uint32_t value)
{
	return std::to_string(value);
}

// The filters: as large as fits (dsize mode 0), or covering the screen
// (mode 1) and cut to it; fast bilinear scaling (the E-350: 624x352 to
// 1280x722 at some 36 a second)
std::string filters(const display::Info &screen, const bool is_zoomed)
{
	const auto size = number(screen.width) + ":" + number(screen.height);
	return is_zoomed ? "dsize=" + size + ":1,scale=0:0,crop=" + size : "dsize=" + size + ":0,scale=0:0";
}

bool send(const std::string_view stream, const std::string_view command)
{
	const std::span bytes{command.data(), command.size()};
	return fs::write(stream, 0, bytes) == bytes.size();
}

} // namespace g19d::player::detail

namespace g19d::player {

bool Player::play(std::string path)
{
	path_ = std::move(path);
	shown_before_ = channels::shown();
	if (!start({})) {
		return false;
	}
	const auto own = channels::terminal_of(channels::OUT);
	if (own != channels::Terminal::NONE) {
		static_cast<void>(channels::show(own));
	}
	qos::runtime::println("g19d: playing {}", path_);
	return true;
}

bool Player::start(const std::string_view from_seconds)
{
	close_streams();
	++starts_;
	commands_ = std::string{COMMANDS} + detail::number(starts_);
	answers_path_ = std::string{ANSWERS} + detail::number(starts_);
	// the ends held, so the streams stay while mplayer comes and goes
	has_streams_ = fs::create(commands_) && fs::create(answers_path_) && fs::hold(commands_, detail::WRITER)
		&& fs::hold(answers_path_, detail::READER);
	// -framedrop: pictures it is late with aren't drawn, so the sound stays in
	// step when others take the shared core's time (a copy over SMB)
	std::vector<std::string> words{std::string{detail::PLAYER}, "-really-quiet", "-framedrop", "-vo", "fbdev", "-geometry", "50%:50%"};
	if (has_streams_) {
		// -really-quiet silences the answers too: global's back on
		words.insert(words.end(), {"-msglevel", "global=4", "-input", "file=/" + commands_});
	}
	if (display::Info screen; display::info(screen)) {
		words.insert(words.end(), {"-vf", detail::filters(screen, is_zoomed_), "-sws", "1"});
	}
	if (!from_seconds.empty()) {
		words.insert(words.end(), {"-ss", std::string{from_seconds}});
	}
	words.push_back(path_);
	const std::vector<std::string_view> arguments{words.begin(), words.end()};
	const qos::runtime::Streams streams{.out = has_streams_ ? std::string_view{answers_path_} : std::string_view{}};
	const auto started = qos::runtime::run(detail::LINUX, arguments, qos::run::Sharing::ALLOWED, streams);
	if (!started) {
		qos::runtime::println(qos::runtime::stream::err(), "g19d: {}: {}", detail::PLAYER, qos::runtime::describe(started.error()));
		close_streams();
		return false;
	}
	program_ = *started;
	position_.clear();
	answers_.clear();
	return true;
}

void Player::take_answers()
{
	if (!has_streams_) {
		return;
	}
	char buffer[512];
	for (;;) {
		const auto count = fs::read(answers_path_, 0, buffer);
		if (count == 0 || count == fs::NOT_YET || count == fs::NO_SIZE) {
			return;
		}
		answers_.append(buffer, count);
		for (auto end = answers_.find('\n'); end != std::string::npos; end = answers_.find('\n')) {
			const std::string_view line{answers_.data(), end};
			if (line.starts_with(detail::POSITION)) {
				position_ = line.substr(detail::POSITION.size());
			}
			answers_.erase(0, end + 1);
		}
	}
}

bool Player::is_playing()
{
	if (!program_) {
		return false;
	}
	take_answers();	// mplayer would wait if they piled up
	if (qos::runtime::status(*program_).status == qos::run::Status::RUNNING) {
		return true;
	}
	program_.reset();
	close_streams();
	give_screen_back();
	return false;
}

bool Player::switch_zoom()
{
	if (!program_ || !has_streams_) {
		return false;
	}
	position_.clear();
	if (!detail::send(commands_, "get_time_pos\n")) {
		return false;
	}
	for (std::uint32_t wait = 0; position_.empty() && wait < detail::MOST_WAITS; ++wait) {
		qos::runtime::rest(detail::REST);
		take_answers();
	}
	if (position_.empty()) {
		return false;
	}
	const auto from = position_;
	static_cast<void>(qos::runtime::end(*program_));
	for (std::uint32_t wait = 0; qos::runtime::status(*program_).status == qos::run::Status::RUNNING && wait < detail::MOST_WAITS; ++wait) {
		qos::runtime::rest(detail::REST);
		take_answers();
	}
	program_.reset();
	is_zoomed_ = !is_zoomed_;
	if (!start(from)) {
		give_screen_back();
		return false;
	}
	return true;
}

void Player::stop()
{
	if (program_) {
		static_cast<void>(qos::runtime::end(*program_));
	}
}

void Player::close_streams()
{
	if (!has_streams_) {
		return;
	}
	fs::let_go(commands_, detail::WRITER);
	fs::let_go(answers_path_, detail::READER);
	static_cast<void>(fs::remove(commands_));
	static_cast<void>(fs::remove(answers_path_));
	has_streams_ = false;
}

void Player::give_screen_back()
{
	if (channels::shown() == channels::terminal_of(channels::OUT)) {	// unless someone chose another meanwhile
		static_cast<void>(channels::show(shown_before_));
	}
}

} // namespace g19d::player
