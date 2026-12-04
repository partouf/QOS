#include "path.h"

#include "error.h"

#include <format>

namespace qosfs {

std::string Path::text() const
{
	return directory.empty() ? name : directory + "/" + name;
}

std::string_view trim_slashes(std::string_view text)
{
	while (!text.empty() && text.front() == '/') {
		text.remove_prefix(1);
	}
	while (!text.empty() && text.back() == '/') {
		text.remove_suffix(1);
	}
	return text;
}

Path parse_path(std::string_view text)
{
	const std::string_view path = trim_slashes(text);
	const std::size_t slash = path.find('/');
	Path result;
	if (slash == std::string_view::npos) {
		result.name = path;
	} else {
		result.directory = path.substr(0, slash);
		result.name = path.substr(slash + 1);
		if (result.name.find('/') != std::string::npos) {
			throw Error(std::format("{}: only one level of directories", text));
		}
	}
	if (result.name.empty()) {
		throw Error(std::format("{}: not a file path", text));
	}
	return result;
}

void check_name(std::string_view name, std::size_t length, std::string_view what)
{
	if (name.empty()) {
		throw Error(std::format("empty {} name", what));
	}
	if (name.size() > length) {
		throw Error(std::format("{} name {} is longer than {} characters", what, name, length));
	}
	if (name.find('\0') != std::string_view::npos || name.find('/') != std::string_view::npos) {
		throw Error(std::format("{} name {} has a '/' or a zero byte", what, name));
	}
}

std::string_view directory_text(std::string_view directory)
{
	return directory.empty() ? "/" : directory;
}

} // namespace qosfs
