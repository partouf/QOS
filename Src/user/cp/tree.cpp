#include "tree.h"

#include "../filetools/copy.h"
#include "../filetools/refusal.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"

#include <cstdint>
#include <string>
#include <vector>

namespace cp::tree::detail {

struct Item {
	std::string path;
	fs::Type type;
	std::vector<Item> items;	// a directory's
};

// All that is in directory. Read before anything is copied: the copy may
// turn out to be inside it (through a link, or a name in another case)
std::vector<Item> read(const std::string &directory)
{
	std::vector<Item> items;
	fs::Entry entry;
	std::string name;
	for (std::uint32_t index = 0; fs::entry(directory, index, entry, name); ++index) {
		items.push_back(Item{directory + "/" + name, entry.type, {}});
	}
	for (auto &item : items) {
		if (item.type == fs::Type::DIRECTORY) {
			item.items = read(item.path);
		}
	}
	return items;
}

bool refuse(const std::string_view path, const std::string_view reason)
{
	filetools::report("cp", filetools::shown(path), reason);
	return false;
}

bool copy(const Item &directory, const std::string_view to, const CopyFile &copy_file)
{
	constexpr std::uint32_t OWNER_MAY_ALL = 0700;	// while it is filled
	const bool is_new = !fs::exists(to);
	if (is_new) {
		if (!fs::make_directory(to)) {
			return refuse(to, filetools::why_refused(to).value_or("fs refused to make this directory (its name, or no room)"));
		}
		filetools::copy_mode(directory.path, to, OWNER_MAY_ALL);
	}
	bool all_copied = true;
	if (qos::runtime::paths::access(directory.path, fs::MAY_READ) == fs::AccessResult::REFUSED) {
		all_copied = refuse(directory.path, "its mode doesn't let you read it (ls -l)");
	}
	for (const auto &item : directory.items) {
		const auto copied_to = filetools::path_in(to, item.path);
		const bool is_copied = item.type == fs::Type::DIRECTORY ? copy(item, copied_to, copy_file)
			: item.type == fs::Type::LINK ? copy_link(item.path, copied_to) : copy_file(item.path, copied_to);
		all_copied = is_copied && all_copied;
	}
	if (is_new) {
		filetools::copy_mode(directory.path, to);
	}
	return all_copied;
}

} // namespace cp::tree::detail

namespace cp::tree {

bool copy_directory(const std::string_view from, const std::string_view to, const CopyFile &copy_file)
{
	detail::Item directory{std::string{from}, fs::Type::DIRECTORY, {}};
	directory.items = detail::read(directory.path);
	return detail::copy(directory, to, copy_file);
}

bool copy_link(const std::string_view from, const std::string_view to)
{
	const auto there = filetools::status_of(to);
	if (from == to) {
		return detail::refuse(from, "is the link itself");
	}
	const auto size = fs::target(from, {});
	std::string target(size == fs::FAILED ? 0 : size, '\0');
	if (size == fs::FAILED || fs::target(from, target) != size) {
		return detail::refuse(from, "this link can't be read");
	}
	if (there && there->type == fs::Type::LINK) {
		static_cast<void>(fs::remove(to));
	}
	switch (fs::make_link(to, target)) {
	case fs::LinkResult::MADE: return true;
	case fs::LinkResult::EXISTS: return detail::refuse(to, "something is there: the link isn't copied over it");
	case fs::LinkResult::NOT_ON_VOLUME: return detail::refuse(from, "a link, which can't be kept there (only on ext4 and FAT volumes)");
	case fs::LinkResult::NO_DIRECTORY:
	case fs::LinkResult::BAD_TARGET:
	case fs::LinkResult::REFUSED: break;
	}
	return detail::refuse(to, filetools::why_refused(to).value_or("fs refused to make this link"));
}

} // namespace cp::tree
