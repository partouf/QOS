// Where pkg keeps what (see layout.h)
#include "layout.h"
#include "files.h"

#include "qos/modules/fs.h"

#include <algorithm>

namespace pkg::layout::detail {

// A line of etc/libpaths as QKernel reads it: without its comment, the
// blanks around it, leading and trailing '/'
std::string_view directory_in(std::string_view line)
{
	if (const auto comment = line.find('#'); comment != std::string_view::npos) {
		line = line.substr(0, comment);
	}
	const auto is_blank = [](const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '/'; };
	while (!line.empty() && is_blank(line.front())) {
		line.remove_prefix(1);
	}
	while (!line.empty() && is_blank(line.back())) {
		line.remove_suffix(1);
	}
	return line;
}

// etc/libpaths written in place (the QOS volume's etc/ has few places, so
// no second file): the new text from the start, then cut to its length
bool rewrite_library_paths(const std::string_view text)
{
	std::uint32_t done = 0;
	while (done < text.size()) {
		const auto written = fs::write(LIBRARY_PATHS, done, text.substr(done));
		if (written == 0 || written == fs::NO_SIZE) {
			return false;
		}
		done += written;
	}
	return fs::truncate(LIBRARY_PATHS, static_cast<std::uint32_t>(text.size()));
}

} // namespace pkg::layout::detail

namespace pkg::layout {

std::string package_directory(const std::string_view name)
{
	return std::string{PACKAGES_ROOT} + std::string{name};
}

std::string state_file(const std::string_view name)
{
	return std::string{PACKAGE_STATES} + "/" + std::string{name} + "/state";
}

std::string version_directory(const std::string_view name, const std::string_view version)
{
	return std::string{PACKAGE_STATES} + "/" + std::string{name} + "/" + std::string{version};
}

std::string installed_file(const std::string_view name)
{
	return std::string{INSTALLED} + "/" + std::string{name};
}

std::vector<std::string> library_path_lines()
{
	std::vector<std::string> directories;
	const auto text = files::read_whole(LIBRARY_PATHS);
	if (!text) {
		return directories;
	}
	for (std::size_t at = 0; at < text->size();) {
		const auto end = std::min(text->find('\n', at), text->size());
		if (const auto directory = detail::directory_in(std::string_view{*text}.substr(at, end - at)); !directory.empty()) {
			directories.emplace_back(directory);
		}
		at = end + 1;
	}
	return directories;
}

bool add_library_directory(const std::string_view directory)
{
	const auto lines = library_path_lines();
	if (std::ranges::find(lines, directory) != lines.end()) {
		return true;
	}
	auto text = files::read_whole(LIBRARY_PATHS);
	if (!text) {
		if (!fs::create(LIBRARY_PATHS)) {
			return false;
		}
		text.emplace();
	}
	if (!text->empty() && !text->ends_with('\n')) {
		*text += '\n';
	}
	*text += std::string{directory} + "\n";
	return detail::rewrite_library_paths(*text);
}

bool remove_library_directory(const std::string_view directory)
{
	const auto text = files::read_whole(LIBRARY_PATHS);
	if (!text) {
		return true;
	}
	std::string kept;
	bool is_changed = false;
	for (std::size_t at = 0; at < text->size();) {
		const auto end = std::min(text->find('\n', at), text->size());
		const auto line = std::string_view{*text}.substr(at, end - at);
		if (detail::directory_in(line) == directory) {
			is_changed = true;
		} else {
			kept += line;
			kept += '\n';
		}
		at = end + 1;
	}
	return !is_changed || detail::rewrite_library_paths(kept);
}

} // namespace pkg::layout
