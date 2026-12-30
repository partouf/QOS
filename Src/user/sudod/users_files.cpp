#include "users_files.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"

namespace sudod::users_files::detail {

std::string path_of(const std::string_view name, const std::string_view end)
{
	return std::string{DIRECTORY} + '/' + std::string{name} + std::string{end};
}

} // namespace sudod::users_files::detail

namespace sudod::users_files {

std::string sudo_key(const std::string_view name) { return detail::path_of(name, ".key"); }
std::string ssh_keys(const std::string_view name) { return detail::path_of(name, ".pub"); }

bool is_ours(const std::string_view path)
{
	fs::Entry entry{};
	return fs::status(path, entry) && entry.type == fs::Type::REGULAR && entry.clearance <= programs::CLEARANCE_DAEMONS;
}

bool write_new(const std::string_view path, const std::string_view text)
{
	if ((fs::exists(path) && !fs::remove(path)) || !fs::create(path)) {
		return false;
	}
	if (fs::write(path, 0, text) != text.size()) {
		fs::remove(path);
		return false;
	}
	return true;
}

bool prepare(const std::string_view text)
{
	return (fs::exists(DIRECTORY) || fs::make_directory(DIRECTORY)) && write_new(NEW, text);
}

bool put_at(const std::string_view path)
{
	return fs::rename(NEW, path);
}

} // namespace sudod::users_files
