// g19d: the daemon of the G19's LCD (Docs/G19Daemon.md), started at boot
// by mods/startup in group 2. Two modes, the menu key switches:
// - text: lines that programs send to the local socket "g19d" (jot -d);
// - media: the folders and films under FOLDER (data/movies, unless given), chosen
//   with the LCD's keys; a film plays with mplayer on the main screen,
//   on g19d's terminal, and the back key ends it; meanwhile the media mode
//   shows the film's name, and the menu key still switches to the text mode
//   and back.
//   sbin/g19d [FOLDER]
// Ends with 1 without the LCD (or the screen's font), 2 if the socket's
// name is taken.
#include "media_mode.h"
#include "panel.h"
#include "player.h"
#include "text_mode.h"

#include "qos/modules/g19.h"
#include "qos/runtime/events.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <string>
#include <vector>

namespace g19d::detail {

constexpr std::uint32_t LOOK_TICKS = 10;	// between two looks at the socket and the player: 0.1 s
constexpr std::string_view USUAL_TOP = "data/movies";

enum class Mode {
	TEXT,
	MEDIA,
};

class Daemon {
public:
	Daemon(panel::Panel panel, std::string top) : panel_{std::move(panel)}, media_{std::move(top)} {}

	bool start()
	{
		keys_ = qos::runtime::Topic::find(g19::KEYS_TOPIC);
		if (!keys_ || !keys_.subscribe()) {
			qos::runtime::println(qos::runtime::stream::err(), "g19d: no keys (the topic {})", g19::KEYS_TOPIC);
		}
		return text_.start();
	}

	[[noreturn]] void run()
	{
		draw();
		for (;;) {
			bool is_changed = false;
			if (qos::runtime::Mailbox::wait(LOOK_TICKS)) {
				events::Event event;
				while (qos::runtime::Mailbox::receive(event)) {
					if (event.topic == keys_.id() && event.kind == g19::KEY_DOWN) {
						is_changed = press(static_cast<g19::Key>(event.key)) || is_changed;
					}
				}
			}
			is_changed = (text_.take_messages() && mode_ == Mode::TEXT) || is_changed;
			if (is_playing_ && !player_.is_playing()) {
				is_playing_ = false;
				is_changed = true;
			}
			if (is_changed) {
				draw();
			}
		}
	}

private:
	// Whether the panel must be drawn again
	bool press(const g19::Key key)
	{
		if (is_playing_ && key == g19::Key::BACK) {
			player_.stop();
			return false;
		}
		if (key == g19::Key::MENU) {
			mode_ = mode_ == Mode::TEXT ? Mode::MEDIA : Mode::TEXT;
			if (mode_ == Mode::MEDIA) {
				media_.list();	// what is there now
			}
			return true;
		}
		if (mode_ == Mode::TEXT) {
			if (key == g19::Key::UP || key == g19::Key::DOWN) {
				text_.scroll(key == g19::Key::UP ? 1 : -1);
				return true;
			}
			return false;
		}
		if (is_playing_) {
			return false;	// the media mode is the page about the film meanwhile
		}
		if (const auto film = media_.press(key)) {
			is_playing_ = player_.play(*film);
		}
		return true;
	}

	void draw()
	{
		if (is_playing_ && mode_ == Mode::MEDIA) {
			const std::vector<panel::Line> lines{{"Playing", true}, {std::string{player_.name()}, false}, {"", false},
				{"back: stop", false}, {"menu: text mode", false}};
			static_cast<void>(panel_.show(lines));
			return;
		}
		const auto lines = mode_ == Mode::TEXT ? text_.lines(panel_.columns(), panel_.rows())
			: media_.lines(panel_.columns(), panel_.rows());
		static_cast<void>(panel_.show(lines));
	}

	panel::Panel panel_;
	text::TextMode text_;
	media::MediaMode media_;
	player::Player player_;
	qos::runtime::Topic keys_;
	Mode mode_ = Mode::TEXT;
	bool is_playing_ = false;
};

} // namespace g19d::detail

int main()
{
	const auto folder = qos::runtime::arguments()[0];
	auto panel = g19d::panel::Panel::open();
	if (!panel) {
		qos::runtime::println(qos::runtime::stream::err(), "g19d: no G19 LCD (/dev/fb1), or the screen has no font");
		return 1;
	}
	g19d::detail::Daemon daemon{std::move(*panel), std::string{folder.empty() ? g19d::detail::USUAL_TOP : folder}};
	if (!daemon.start()) {
		qos::runtime::println(qos::runtime::stream::err(), "g19d: the socket {} is taken", g19d::text::NAME);
		return 2;
	}
	daemon.run();
}
