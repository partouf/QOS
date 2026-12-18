#include "listing.h"

#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <algorithm>

namespace ls::listing::detail {

std::string_view name_of(const fs::Entry &entry)
{
	return {entry.name, entry.name_length < sizeof(entry.name) ? entry.name_length : sizeof(entry.name)};
}

std::string joined(const std::string_view directory, const std::string_view name)
{
	std::string path{directory};
	if (!path.empty()) {
		path += '/';
	}
	path += name;
	return path;
}

std::uint32_t size_of(const Item &item)
{
	return item.entry.size == fs::NO_SIZE ? 0 : item.entry.size;
}

// . or .. of directory, for -a
std::optional<Item> dot(const Item &directory, const std::string_view name)
{
	const auto parent = directory.path.rfind('/');
	auto path = name == "." ? directory.path
		: parent == std::string::npos ? std::string{} : directory.path.substr(0, parent);
	Item item{std::string{name}, path, {}};
	if (!fs::status(item.path, item.entry)) {
		return std::nullopt;
	}
	return item;
}

} // namespace ls::listing::detail

namespace ls::listing {

bool is_directory(const Item &item)
{
	return item.entry.type == fs::Type::DIRECTORY;
}

bool leads_to_directory(const Item &item)
{
	struct stat status;
	return item.entry.type == fs::Type::LINK && stat(("/" + item.path).c_str(), &status) == 0 && S_ISDIR(status.st_mode);
}

std::optional<Item> find(const std::string_view name)
{
	char resolved[PATH_MAX];
	if (realpath(std::string{name}.c_str(), resolved) == nullptr) {
		return std::nullopt;
	}
	Item item{std::string{name}, std::string{resolved + 1}, {}};	// without the root's '/'
	if (!fs::status(item.path, item.entry)) {
		return std::nullopt;
	}
	return item;
}

std::vector<Item> read(const Item &directory, const options::Options &options)
{
	std::vector<Item> items;
	if (options.shows_dots) {
		for (const std::string_view name : {".", ".."}) {
			if (auto item = detail::dot(directory, name)) {
				items.push_back(std::move(*item));
			}
		}
	}
	fs::Entry entry;
	for (std::uint32_t index = 0; fs::entry(directory.path, index, entry); ++index) {
		const auto name = detail::name_of(entry);
		if (name.starts_with('.') && !options.shows_hidden) {
			continue;
		}
		items.push_back(Item{std::string{name}, detail::joined(directory.path, name), entry});
	}
	return items;
}

void sort(std::vector<Item> &items, const options::Options &options)
{
	if (options.order == options::Order::DIRECTORY) {
		return;
	}
	const auto by_name = [](const Item &a, const Item &b) { return a.name < b.name; };
	const auto by_size = [&by_name](const Item &a, const Item &b) {
		const auto size_a = detail::size_of(a);
		const auto size_b = detail::size_of(b);
		return size_a != size_b ? size_a > size_b : by_name(a, b);
	};
	if (options.order == options::Order::SIZE) {
		std::ranges::stable_sort(items, by_size);
	} else {
		std::ranges::stable_sort(items, by_name);
	}
	if (options.is_reversed) {
		std::ranges::reverse(items);
	}
}

} // namespace ls::listing
