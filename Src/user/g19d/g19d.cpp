// g19d: the daemon of the G19's LCD (Docs/G19Daemon.md), started at boot
// by mods/startup with clearance 2. Three modes, the menu key goes from one to
// the next:
// - text: lines that programs send to the local socket "g19d" (jot -d);
// - media: the folders and films under FOLDER (data/movies, unless given), chosen
//   with the LCD's keys; a film plays with mplayer on the main screen,
//   on g19d's terminal, and the back key ends it, OK zooms in and out; meanwhile the media mode
//   shows the film's name, and the menu key still switches;
// - sound: the volume and mute, as audioctl shows them (changed by the
//   keyboard's special keys and audioctl, not here).
//   sbin/g19d [FOLDER]
// Ends with 1 without the LCD (or the screen's font), 2 if the socket's
// name is taken.
#include "media_mode.h"
#include "panel.h"
#include "player.h"
#include "sound_mode.h"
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
	SOUND,
};

Mode next_after(const Mode mode)
{
	return mode == Mode::TEXT ? Mode::MEDIA : mode == Mode::MEDIA ? Mode::SOUND : Mode::TEXT;
}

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
			is_changed = (sound_.has_changed() && mode_ == Mode::SOUND) || is_changed;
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
		if (is_playing_ && key == g19::Key::OK) {
			return player_.switch_zoom();
		}
		if (key == g19::Key::MENU) {
			mode_ = next_after(mode_);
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
		if (mode_ == Mode::SOUND) {
			return false;	// only shown: the keyboard's keys change it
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
				{"back: stop", false}, {player_.is_zoomed() ? "OK: whole picture" : "OK: zoom in", false},
				{"menu: sound, then text", false}};
			static_cast<void>(panel_.show(lines));
			return;
		}
		const auto lines = mode_ == Mode::TEXT ? text_.lines(panel_.columns(), panel_.rows())
			: mode_ == Mode::SOUND ? sound_.lines(panel_.columns()) : media_.lines(panel_.columns(), panel_.rows());
		static_cast<void>(panel_.show(lines));
	}

	panel::Panel panel_;
	text::TextMode text_;
	media::MediaMode media_;
	player::Player player_;
	sound::SoundMode sound_;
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
