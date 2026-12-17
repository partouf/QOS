// photos [FOLDER] [SECONDS]: the photos (.JPG) in a folder, one after the
// other on the whole screen, with mplayer (data/bin, Docs/LinuxGraphics.md):
// q ends it, space pauses. Without a folder: all on the card in the card
// reader. Ends as mplayer does; 1 if there are no photos, 2 if an argument is
// wrong.
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <glob.h>

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace photos::detail {

using namespace std::literals;

constexpr std::string_view CARD = "/card/DCIM/*";	// a camera's folders
constexpr std::string_view LINUX = "bin/linux";
constexpr std::string_view PLAYER = "/data/bin/mplayer";
constexpr std::uint32_t USUAL_SECONDS = 5;
constexpr std::uint32_t MOST_SECONDS = 3600;

struct Wanted {
	std::string folder{CARD};
	std::uint32_t seconds = USUAL_SECONDS;
};

std::optional<std::uint32_t> seconds_in(const std::string_view word)
{
	std::uint32_t seconds = 0;
	const auto *const last = word.data() + word.size();
	const auto [end, error] = std::from_chars(word.data(), last, seconds);
	return error == std::errc{} && end == last && seconds != 0 && seconds <= MOST_SECONDS ? std::optional{seconds} : std::nullopt;
}

std::optional<Wanted> wanted()
{
	const auto arguments = qos::runtime::arguments();
	Wanted result;
	if (arguments.size() > 2) {
		return std::nullopt;
	}
	for (std::size_t i = 0; i < arguments.size(); ++i) {
		const std::string_view word = arguments[i];
		if (const auto seconds = seconds_in(word); seconds && i + 1 == arguments.size()) {
			result.seconds = *seconds;
		} else if (i == 0 && !word.starts_with('-')) {
			result.folder = word.ends_with('/') ? word.substr(0, word.size() - 1) : word;
		} else {
			return std::nullopt;
		}
	}
	return result;
}

std::size_t count(const std::string &pattern)
{
	glob_t found{};
	const auto photos = glob(pattern.c_str(), 0, nullptr, &found) == 0 ? found.gl_pathc : 0;
	globfree(&found);
	return photos;
}

// "0.2000" for 5: mplayer wants photos per second
std::string per_second(const std::uint32_t seconds)
{
	constexpr std::uint32_t PARTS = 10000;
	const auto parts = std::to_string(PARTS / seconds);
	return seconds == 1 ? "1"s : "0."s + std::string(4 - parts.size(), '0') + parts;
}

} // namespace photos::detail

int main()
{
	using namespace photos::detail;
	const auto show = wanted();
	if (!show) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: photos [FOLDER] [SECONDS]");
		return 2;
	}
	const auto pattern = show->folder + "/*.JPG";
	const auto photos = count(pattern);
	if (photos == 0) {
		qos::runtime::println(qos::runtime::stream::err(), "photos: none in {}", show->folder);
		return 1;
	}
	qos::runtime::println("{} photos, {} seconds each: q ends, space pauses", photos, show->seconds);
	qos::runtime::stream::out().flush();
	const auto started = qos::runtime::run(LINUX, {PLAYER, "-noconfig", "all", "-nosound", "-really-quiet", "-vo", "fbdev",
		"-vf", "scale=960:720", "-sws", "1", "-geometry", "50%:50%", "-mf", "type=jpg:fps=" + per_second(show->seconds),
		"mf://" + pattern}, qos::run::Sharing::ONLY);
	if (!started) {
		qos::runtime::println(qos::runtime::stream::err(), "photos: {}: {}", PLAYER, qos::runtime::describe(started.error()));
		return 1;
	}
	constexpr std::uint32_t REST = 20000;	// microseconds
	auto now = qos::runtime::status(*started);
	while (now.status == qos::run::Status::RUNNING) {
		qos::runtime::rest(REST);
		now = qos::runtime::status(*started);
	}
	return static_cast<int>(now.exit_code);
}
