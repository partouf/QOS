// Links in the disk's path space (links.h)
#include "links.h"
#include "disk.h"
#include "layers/layer.h"
#include "mounts.h"

#include "qos/config_file.h"
#include "qos/config_reader.h"
#include "qos/spinlock.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs::links::detail {

struct Link {
	std::string path;	// "etc/ssl"
	std::string target;	// "data/etc/ssl"
};

std::vector<Link> *table = nullptr;	// made at the first reload with links; swapped whole
constinit std::atomic<std::uint32_t> count{0};	// links in table: 0 lets every path through unchecked
constinit qos::SpinLock lock;	// table and what it points to

// A path as fs takes it: without leading or trailing '/'s
std::string_view trimmed(std::string_view path)
{
	while (path.starts_with('/')) {
		path.remove_prefix(1);
	}
	while (path.ends_with('/')) {
		path.remove_suffix(1);
	}
	return path;
}

// The directory that holds path ("etc/ssl" -> "etc", "ssl" -> "")
std::string_view directory_of(const std::string_view path)
{
	const auto slash = path.rfind('/');
	return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

// The last part of path ("etc/ssl" -> "ssl")
std::string_view name_in(const std::string_view path)
{
	const auto slash = path.rfind('/');
	return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

// Whether a part of path is empty, "." or ".." (fs takes none of those)
bool has_odd_part(const std::string_view path)
{
	std::string_view rest = path;
	while (true) {
		const auto slash = rest.find('/');
		const auto part = rest.substr(0, slash);
		if (part.empty() || part == "." || part == "..") {
			return true;
		}
		if (slash == std::string_view::npos) {
			return false;
		}
		rest.remove_prefix(slash + 1);
	}
}

// What is at path without links: under a mount point of every program
// (data) the layer's, else the disk's
bool status_without_links(const std::string_view path, Listed &entry)
{
	if (const auto mounted = mounts::find(programs::NONE, path)) {
		return mounted->layer->status(mounted->holder, mounted->relative, entry);
	}
	return disk::status(path, entry);
}

// Why path can't be a link (empty if it can): links.h
std::string_view why_not_a_link(const std::string_view path, const std::vector<Link> &before)
{
	if (path.empty() || path.size() > PATH_LIMIT || has_odd_part(path)) {
		return "not a path for a link";
	}
	Listed entry;
	if (status_without_links(path, entry)) {
		return "something is there";
	}
	const auto directory = directory_of(path);
	if (!directory.empty() && !(status_without_links(directory, entry) && entry.type == Type::DIRECTORY)) {
		return "its directory isn't there";
	}
	for (const auto &link : before) {
		if (link.path == path) {
			return "a link already";
		}
	}
	return {};
}

// What follows of path after link ("etc/ssl/x" after "etc/ssl": "/x", the
// link itself ""); nothing if path isn't the link or under it
std::optional<std::string_view> rest_after(const std::string_view path, const std::string_view link)
{
	if (!path.starts_with(link) || (path.size() > link.size() && path[link.size()] != '/')) {
		return std::nullopt;
	}
	return path.substr(link.size());
}

// path with the first link on it replaced by its target; nothing if there is
// no link on path (or only at its end, and last is KEEP)
std::optional<std::string> one_hop(const std::string_view path, const Last last)
{
	const qos::SpinLock::Hold hold{lock};
	if (table == nullptr) {
		return std::nullopt;
	}
	for (const auto &link : *table) {
		const auto rest = rest_after(path, link.path);
		if (rest && (!rest->empty() || last == Last::FOLLOW)) {
			std::string followed = link.target;
			followed += *rest;
			return followed;
		}
	}
	return std::nullopt;
}

// The links of LINKS_FILE; its problems said
std::vector<Link> read_file()
{
	std::vector<Link> links;
	const auto text = qos::config::load(LINKS_FILE);
	if (!text) {
		return links;
	}
	qos::config::Reader file{*text};
	while (file.next_line()) {
		const auto path = trimmed(file.word());
		const auto target = trimmed(file.word());
		if (!file.is_line_good()) {
			continue;
		}
		if (const auto why = why_not_a_link(path, links); !why.empty()) {
			file.refuse(why);
		} else if (target.empty() || target.size() > PATH_LIMIT || has_odd_part(target)) {
			file.refuse("no target, or not a path");
		} else {
			links.push_back(Link{std::string{path}, std::string{target}});
		}
	}
	qos::config::print_problems(LINKS_FILE, file.problems());
	return links;
}

} // namespace fs::links::detail

namespace fs::links {

Followed::Followed(const std::string_view path, const Last last) : path_{path}
{
	if (detail::count.load(std::memory_order_acquire) == 0) {
		return;
	}
	// links come first, before the mount points (data/x may be a link too)
	for (std::uint32_t hops = 0; hops < HOPS_LIMIT; ++hops) {
		auto followed = detail::one_hop(path_, last);
		if (!followed) {
			return;
		}
		storage_ = std::move(followed);
		path_ = *storage_;
	}
}

std::string_view Followed::path() const
{
	return path_;
}

std::uint32_t reload()
{
	auto links = detail::read_file();
	const auto now = static_cast<std::uint32_t>(links.size());
	auto *made = new std::vector<detail::Link>{std::move(links)};
	std::vector<detail::Link> *before = nullptr;
	{
		const qos::SpinLock::Hold hold{detail::lock};
		before = detail::table;
		detail::table = made;
		detail::count.store(now, std::memory_order_release);
	}
	delete before;
	return now;
}

std::optional<std::string> target(const std::string_view path)
{
	if (detail::count.load(std::memory_order_acquire) == 0) {
		return std::nullopt;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	for (const auto &link : *detail::table) {
		if (link.path == path) {
			return "/" + link.target;
		}
	}
	return std::nullopt;
}

Listed entry_of(const std::string_view path, const std::string_view target)
{
	return layers::entry_named(detail::name_in(path), Type::LINK, static_cast<std::uint32_t>(target.size()));
}

bool entry(const std::string_view directory, std::uint32_t index, Listed &entry)
{
	if (detail::count.load(std::memory_order_acquire) == 0) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	for (const auto &link : *detail::table) {
		if (detail::directory_of(link.path) != directory) {
			continue;
		}
		if (index == 0) {
			entry = entry_of(link.path, "/" + link.target);
			return true;
		}
		--index;
	}
	return false;
}

} // namespace fs::links
