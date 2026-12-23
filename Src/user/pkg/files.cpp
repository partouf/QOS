// Files through the module fs (see files.h)
#include "files.h"

#include "qos/modules/fs.h"

#include <algorithm>
#include <span>

namespace pkg::files {

std::optional<std::string> read_whole(const std::string_view path)
{
	const auto size = fs::size(path);
	if (size == fs::NO_SIZE) {
		return std::nullopt;
	}
	std::string text(size, '\0');
	std::uint32_t done = 0;
	while (done < size) {
		const auto got = fs::read(path, done, std::span<char>{text}.subspan(done));
		if (got == 0 || got == fs::NO_SIZE) {
			return std::nullopt;
		}
		done += got;
	}
	return text;
}

bool write_whole(const std::string_view path, const std::string_view text)
{
	const auto new_path = std::string{path} + ".new";
	if (fs::exists(new_path) && !fs::remove(new_path)) {
		return false;
	}
	if (!fs::create(new_path)) {
		return false;
	}
	std::uint32_t done = 0;
	while (done < text.size()) {
		const auto written = fs::write(new_path, done, text.substr(done));
		if (written == 0 || written == fs::NO_SIZE) {
			static_cast<void>(fs::remove(new_path));
			return false;
		}
		done += written;
	}
	if (!fs::rename(new_path, path)) {
		static_cast<void>(fs::remove(new_path));
		return false;
	}
	return true;
}

std::string_view directory_of(const std::string_view path)
{
	const auto slash = path.rfind('/');
	return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

bool is_directory(const std::string_view path)
{
	fs::Entry entry;
	return fs::status(path, entry) && entry.type == fs::Type::DIRECTORY;
}

bool make_directories(const std::string_view path)
{
	if (path.empty() || is_directory(path)) {
		return true;
	}
	if (!make_directories(directory_of(path))) {
		return false;
	}
	return fs::make_directory(path) || is_directory(path);
}

std::vector<std::string> names_in(const std::string_view directory)
{
	std::vector<std::string> names;
	fs::Entry entry;
	std::string name;
	for (std::uint32_t index = 0; fs::entry(directory, index, entry, name); ++index) {
		if (name != "." && name != "..") {
			names.push_back(name);
		}
	}
	return names;
}

void remove_empty_directories(std::string_view path, const std::string_view stop)
{
	while (!path.empty() && path != stop && path.starts_with(stop) && is_directory(path) && names_in(path).empty()) {
		if (!fs::remove(path)) {
			return;
		}
		path = directory_of(path);
	}
}

bool remove_tree(const std::string_view path)
{
	if (!fs::exists(path)) {
		return true;
	}
	if (!is_directory(path)) {
		return fs::remove(path);
	}
	bool removed_all = true;
	for (const auto &name : names_in(path)) {
		removed_all = remove_tree(std::string{path} + "/" + name) && removed_all;
	}
	return fs::remove(path) && removed_all;
}

} // namespace pkg::files
