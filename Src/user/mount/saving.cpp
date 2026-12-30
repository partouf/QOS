#include "saving.h"

#include "qos/modules/fs.h"

#include <cstddef>
#include <span>

namespace saving {

std::optional<std::string> mounts()
{
	const auto size = fs::size(fs::MOUNTS_FILE);
	if (size == fs::NO_SIZE) {
		return fs::exists(fs::MOUNTS_FILE) ? std::nullopt : std::optional{std::string{}};
	}
	std::string text(size, '\0');
	std::size_t done = 0;
	while (done < text.size()) {
		const auto got = fs::read(fs::MOUNTS_FILE, done, std::span{text}.subspan(done));
		if (got == 0 || got == fs::FAILED) {
			return std::nullopt;
		}
		done += got;
	}
	return text;
}

bool replace(const std::string_view path, const std::string_view text)
{
	if (!fs::exists(path) && !fs::create(path)) {
		return false;
	}
	std::size_t done = 0;
	while (done < text.size()) {
		const auto written = fs::write(path, done, text.substr(done));
		if (written == 0 || written == fs::FAILED) {
			return false;
		}
		done += written;
	}
	return fs::truncate(path, text.size());
}

bool replace_mounts(const std::string_view text)
{
	return replace(fs::MOUNTS_FILE, text);
}

} // namespace saving
