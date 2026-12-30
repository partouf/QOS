#include "listing.h"

#include "qos/runtime/paths.h"

#include <stdlib.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdlib>
#include <memory>

namespace ls::listing::detail {

std::string joined(const std::string_view directory, const std::string_view name)
{
	std::string path{directory};
	if (!path.empty()) {
		path += '/';
	}
	path += name;
	return path;
}

std::uint64_t size_of(const Item &item)
{
	return item.entry.size == fs::NO_SIZE ? 0 : item.entry.size;
}

// . or .. of directory, for -a
std::optional<Item> dot(const Item &directory, const std::string_view name)
{
	const auto parent = directory.path.rfind('/');
	auto path = name == "." ? directory.path
		: parent == std::string::npos ? std::string{} : directory.path.substr(0, parent);
	Item item{std::string{name}, path, {}, 0, {}};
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
	// as long as it is (realpath with nullptr: on the heap)
	const std::unique_ptr<char, decltype(&std::free)> resolved{realpath(std::string{name}.c_str(), nullptr), &std::free};
	if (resolved == nullptr) {
		return std::nullopt;
	}
	Item item{std::string{name}, std::string{resolved.get() + 1}, {}, 0, {}};	// without the root's '/'
	if (!fs::status(item.path, item.entry)) {
		return std::nullopt;
	}
	return item;
}

bool is_out_of_reach(const std::string_view name)
{
	return qos::runtime::paths::access(qos::runtime::paths::fs_path(name), 0) == fs::AccessResult::REFUSED;
}

bool may_list(const Item &directory)
{
	return qos::runtime::paths::access(directory.path, fs::MAY_READ) != fs::AccessResult::REFUSED;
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
	std::string name;
	for (std::uint32_t index = 0; fs::entry(directory.path, index, entry, name); ++index) {
		if (name.starts_with('.') && !options.shows_hidden) {
			continue;
		}
		items.push_back(Item{name, detail::joined(directory.path, name), entry, 0, {}});
	}
	return items;
}

void add_details(const std::span<Item> items, const options::Options &options)
{
	for (auto &item : items) {
		if (options.needs_times()) {
			item.modified = fs::modified(item.path);
		}
		fs::Ownership ownership;
		if (options.is_long && fs::ownership(item.path, ownership)) {
			item.ownership = ownership;
		}
	}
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
	const auto by_time = [&by_name](const Item &a, const Item &b) {
		return a.modified != b.modified ? a.modified > b.modified : by_name(a, b);
	};
	if (options.order == options::Order::SIZE) {
		std::ranges::stable_sort(items, by_size);
	} else if (options.order == options::Order::TIME) {
		std::ranges::stable_sort(items, by_time);
	} else {
		std::ranges::stable_sort(items, by_name);
	}
	if (options.is_reversed) {
		std::ranges::reverse(items);
	}
}

} // namespace ls::listing
