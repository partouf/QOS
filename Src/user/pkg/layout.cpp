// Where pkg keeps what (see layout.h)
#include "layout.h"
#include "files.h"

#include "links_file.h"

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

// A file of etc/ written in place (the QOS volume's etc/ has few places,
// so no second file): the new text from the start, then cut to its length
bool rewrite_in_place(const std::string_view path, const std::string_view text)
{
	std::uint32_t done = 0;
	while (done < text.size()) {
		const auto written = fs::write(path, done, text.substr(done));
		if (written == 0 || written == fs::NO_SIZE) {
			return false;
		}
		done += written;
	}
	return fs::truncate(path, static_cast<std::uint32_t>(text.size()));
}

bool rewrite_library_paths(const std::string_view text)
{
	return rewrite_in_place(LIBRARY_PATHS, text);
}

// fs::LINKS_FILE changed from before to after, fs reading it again; false,
// and the file as it was, if it can't be written
bool change_links(const std::string_view before, const std::string_view after)
{
	if (!fs::exists(fs::LINKS_FILE) && !fs::create(fs::LINKS_FILE)) {
		return false;
	}
	if (!rewrite_in_place(fs::LINKS_FILE, after)) {
		static_cast<void>(rewrite_in_place(fs::LINKS_FILE, before));
		return false;
	}
	static_cast<void>(fs::reload_links());
	return true;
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

std::string installed_manifest_directory(const std::string_view name)
{
	return std::string{INSTALLED_MANIFESTS} + "/" + std::string{name};
}

std::optional<std::string> link_target(const std::string_view path)
{
	fs::Entry entry;
	if (!fs::status(path, entry) || entry.type != fs::Type::LINK) {
		return std::nullopt;
	}
	std::string target(entry.size, '\0');
	const auto length = fs::target(path, target);
	if (length == fs::NO_SIZE || length > target.size()) {
		return std::nullopt;
	}
	target.resize(length);
	const auto start = target.find_first_not_of('/');
	return start == std::string::npos ? std::string{} : target.substr(start);
}

bool add_link(const std::string_view path, const std::string_view target)
{
	const auto text = files::read_whole(fs::LINKS_FILE).value_or(std::string{});
	const auto changed = ln::links_file::with_link(ln::links_file::without_link(text, path), path, target);
	if (!detail::change_links(text, changed)) {
		return false;
	}
	if (link_target(path) != target) {	// fs refused it: something is there
		static_cast<void>(detail::change_links(changed, text));
		return false;
	}
	return true;
}

bool remove_link(const std::string_view path)
{
	const auto text = files::read_whole(fs::LINKS_FILE);
	if (!text || !ln::links_file::has_link(*text, path)) {
		return true;
	}
	return detail::change_links(*text, ln::links_file::without_link(*text, path));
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
