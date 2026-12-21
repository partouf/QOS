// The media mode (see media_mode.h)
#include "media_mode.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <string_view>

namespace g19d::media::detail {

// What mplayer plays here (by extension, case ignored)
constexpr std::array<std::string_view, 13> FILMS = {
	"avi", "divx", "mp4", "mkv", "mpg", "mpeg", "mov", "webm", "wmv", "flv", "m4v", "ogv", "ts",
};

std::string lower(std::string_view text)
{
	std::string result{text};
	std::ranges::transform(result, result.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return result;
}

bool is_film(const std::string_view name)
{
	const auto dot = name.rfind('.');
	return dot != std::string_view::npos && std::ranges::contains(FILMS, std::string_view{lower(name.substr(dot + 1))});
}

std::string_view last_part(const std::string_view path)
{
	const auto slash = path.rfind('/');
	return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

} // namespace g19d::media::detail

namespace g19d::media {

MediaMode::MediaMode(std::string top) : top_{std::move(top)}
{
	enter(top_);
}

void MediaMode::enter(std::string folder)
{
	folder_ = std::move(folder);
	chosen_ = 0;
	list();
}

void MediaMode::list()
{
	entries_.clear();
	std::vector<Entry> films;
	const std::filesystem::path folder{std::string_view{folder_}};
	for (const auto &entry : std::filesystem::directory_iterator{folder}) {
		const auto name = std::string{detail::last_part(entry.path().native())};
		if (name.empty() || name.front() == '.') {
			continue;
		}
		if (entry.is_directory()) {
			entries_.push_back({name, true});
		} else if (detail::is_film(name)) {
			films.push_back({name, false});
		}
	}
	const auto by_name = [](const Entry &a, const Entry &b) { return detail::lower(a.name) < detail::lower(b.name); };
	std::ranges::sort(entries_, by_name);
	std::ranges::sort(films, by_name);
	entries_.insert(entries_.end(), films.begin(), films.end());
	chosen_ = std::min(chosen_, entries_.empty() ? 0 : entries_.size() - 1);
}

std::string MediaMode::path_of(const Entry &entry) const
{
	return folder_ + "/" + entry.name;
}

std::optional<std::string> MediaMode::press(const g19::Key key)
{
	switch (key) {
	case g19::Key::UP:
		chosen_ = chosen_ == 0 ? chosen_ : chosen_ - 1;
		break;
	case g19::Key::DOWN:
		chosen_ = chosen_ + 1 < entries_.size() ? chosen_ + 1 : chosen_;
		break;
	case g19::Key::OK:
	case g19::Key::RIGHT:
		if (chosen_ < entries_.size()) {
			const auto &entry = entries_[chosen_];
			if (entry.is_folder) {
				enter(path_of(entry));
			} else {
				return "/" + path_of(entry);
			}
		}
		break;
	case g19::Key::BACK:
	case g19::Key::LEFT:
		if (folder_ != top_) {
			const auto left = std::string{detail::last_part(folder_)};
			enter(folder_.substr(0, folder_.rfind('/')));
			const auto found = std::ranges::find(entries_, left, &Entry::name);
			chosen_ = found == entries_.end() ? 0 : static_cast<std::size_t>(found - entries_.begin());
		}
		break;
	default:
		break;
	}
	return std::nullopt;
}

std::vector<panel::Line> MediaMode::lines(const std::uint32_t columns, const std::uint32_t rows) const
{
	std::vector<panel::Line> result;
	auto title = "/" + folder_;
	if (title.size() > columns) {
		title = "..." + title.substr(title.size() - (columns - 3));
	}
	result.push_back({title, true});
	if (entries_.empty()) {
		result.push_back({"(no folders or films here)", false});
		return result;
	}
	const std::size_t room = rows - 1;
	const std::size_t first = chosen_ >= room ? chosen_ - room + 1 : 0;
	for (std::size_t i = first; i < entries_.size() && i < first + room; ++i) {
		const auto &entry = entries_[i];
		auto text = (i == chosen_ ? ">" : " ") + entry.name + (entry.is_folder ? "/" : "");
		result.push_back({text.substr(0, columns), i == chosen_});
	}
	return result;
}

} // namespace g19d::media
