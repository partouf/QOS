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

#include <algorithm>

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
	std::string target;	// "data/etc/ssl": where it leads, from the root
	std::string written;	// what fs::target gives: "/data/etc/ssl", or on a volume as made ("../x/y.js")
};

// A volume mounted for everyone whose layer keeps links: its links, their
// paths from the root (point/...)
struct VolumeLinks {
	std::string point;
	layers::Layer *layer;
	std::vector<Link> links;
};

std::vector<Link> *table = nullptr;	// made at the first reload with links; swapped whole
constinit std::atomic<std::uint32_t> count{0};	// links in table: 0 lets every path through unchecked
constinit qos::SpinLock lock;	// table and what it points to

// The lists the table is made of, changed only under edit_lock, which is
// held across a change and the writing of its volume's file (taken before
// the volume's own locks; lock only briefly inside it)
std::vector<Link> *system_links = nullptr;
std::vector<VolumeLinks> *volumes = nullptr;
constinit qos::SpinLock edit_lock;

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

// The table made again from the system's links and every volume's (under edit_lock)
void publish()
{
	auto *made = new std::vector<Link>;
	if (system_links != nullptr) {
		made->insert(made->end(), system_links->begin(), system_links->end());
	}
	if (volumes != nullptr) {
		for (const auto &volume : *volumes) {
			made->insert(made->end(), volume.links.begin(), volume.links.end());
		}
	}
	const auto now = static_cast<std::uint32_t>(made->size());
	std::vector<Link> *before = nullptr;
	{
		const qos::SpinLock::Hold hold{lock};
		before = table;
		table = made;
		count.store(now, std::memory_order_release);
	}
	delete before;
}

// path's parts "." gone and ".." taken back (none past the root)
std::string normalized(const std::string_view path)
{
	std::vector<std::string_view> parts;
	std::string_view rest = path;
	while (!rest.empty()) {
		const auto slash = rest.find('/');
		const auto part = rest.substr(0, slash);
		if (part == "..") {
			if (!parts.empty()) {
				parts.pop_back();
			}
		} else if (!part.empty() && part != ".") {
			parts.push_back(part);
		}
		rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1);
	}
	std::string joined;
	for (const auto part : parts) {
		joined += joined.empty() ? "" : "/";
		joined += part;
	}
	return joined;
}

// Where a link at path whose target is written leads, from the root
std::string resolved(const std::string_view path, const std::string_view written)
{
	if (written.starts_with('/')) {
		return normalized(written);
	}
	std::string from{directory_of(path)};
	from += '/';
	from += written;
	return normalized(from);
}

// one_hop for the links a mounted file system has itself (ext4)
std::optional<std::string> file_system_hop(const std::string_view path, const Last last)
{
	const auto mounted = mounts::of_caller(path);
	if (!mounted || mounted->relative.empty()) {
		return std::nullopt;
	}
	const auto link = mounted->layer->link_on(mounted->relative, last == Last::FOLLOW);
	if (!link) {
		return std::nullopt;
	}
	const auto end = path.size() - mounted->relative.size() + link->end;
	auto followed = resolved(path.substr(0, end), link->target);
	followed += path.substr(followed.empty() ? std::min(end + 1, path.size()) : end);
	return followed;
}

// The volume path is on (its first part the point); nullptr if none (under edit_lock)
VolumeLinks *volume_of(const std::string_view path)
{
	if (volumes == nullptr) {
		return nullptr;
	}
	const auto point = path.substr(0, path.find('/'));
	for (auto &volume : *volumes) {
		if (volume.point == point) {
			return &volume;
		}
	}
	return nullptr;
}

// path within its volume ("data/x/y" on data: "x/y")
std::string_view in_volume(const VolumeLinks &volume, const std::string_view path)
{
	return path.size() > volume.point.size() ? path.substr(volume.point.size() + 1) : std::string_view{};
}

// A volume's links as its file has them: "path in the volume\ttarget as written\n"
std::string text_of(const VolumeLinks &volume)
{
	std::string text;
	for (const auto &link : volume.links) {
		text += in_volume(volume, link.path);
		text += '\t';
		text += link.written;
		text += '\n';
	}
	return text;
}

// Whether any link (the system's or a volume's) is at path (under edit_lock)
bool is_any_link(const std::string_view path)
{
	const qos::SpinLock::Hold hold{lock};
	if (table == nullptr) {
		return false;
	}
	for (const auto &link : *table) {
		if (link.path == path) {
			return true;
		}
	}
	return false;
}

// The volume's links written to its file; on failure the links as they were
bool save(VolumeLinks &volume, std::vector<Link> before)
{
	if (volume.layer->write_links(text_of(volume))) {
		return true;
	}
	volume.links = std::move(before);
	return false;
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
			links.push_back(Link{std::string{path}, std::string{target}, "/" + std::string{target}});
		}
	}
	qos::config::print_problems(LINKS_FILE, file.problems());
	return links;
}

} // namespace fs::links::detail

namespace fs::links {

Followed::Followed(const std::string_view path, const Last last) : path_{path}
{
	// links come first, before the mount points (data/x may be a link too)
	for (std::uint32_t hops = 0; hops < HOPS_LIMIT; ++hops) {
		auto followed = detail::count.load(std::memory_order_acquire) != 0 ? detail::one_hop(path_, last) : std::nullopt;
		if (!followed) {
			followed = detail::file_system_hop(path_, last);
		}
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
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::edit_lock};
	delete detail::system_links;
	detail::system_links = new std::vector<detail::Link>{std::move(links)};
	detail::publish();
	return now;
}

void add_volume(const std::string_view point, layers::Layer &layer)
{
	const auto text = layer.read_links();
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::edit_lock};
	if (detail::volumes == nullptr) {
		detail::volumes = new std::vector<detail::VolumeLinks>;
	}
	detail::VolumeLinks volume{std::string{point}, &layer, {}};
	for (std::string_view rest = text ? std::string_view{*text} : std::string_view{}; !rest.empty();) {
		const auto end = std::min(rest.find('\n'), rest.size());
		const auto line = rest.substr(0, end);
		rest.remove_prefix(std::min(end + 1, rest.size()));
		const auto tab = line.find('\t');
		if (tab == std::string_view::npos || tab == 0 || tab + 1 == line.size()) {
			continue;	// not a link's line
		}
		std::string path{point};
		path += '/';
		path += line.substr(0, tab);
		const auto written = line.substr(tab + 1);
		volume.links.push_back(detail::Link{path, detail::resolved(path, written), std::string{written}});
	}
	detail::volumes->push_back(std::move(volume));
	detail::publish();
}

void drop_volume(const std::string_view point)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::edit_lock};
	if (detail::volumes == nullptr) {
		return;
	}
	std::erase_if(*detail::volumes, [point](const detail::VolumeLinks &volume) { return volume.point == point; });
	detail::publish();
}

Change make(const std::string_view path, const std::string_view target)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::edit_lock};
	auto *const volume = detail::volume_of(path);
	if (volume == nullptr || detail::in_volume(*volume, path).empty()) {
		return Change::NOT_ON_VOLUME;
	}
	Listed entry;
	if (detail::is_any_link(path) || detail::status_without_links(path, entry)) {
		return Change::EXISTS;
	}
	const auto directory = detail::directory_of(path);
	if (!(detail::status_without_links(directory, entry) && entry.type == Type::DIRECTORY)) {
		return Change::NO_DIRECTORY;
	}
	auto before = volume->links;
	volume->links.push_back(detail::Link{std::string{path}, detail::resolved(path, target), std::string{target}});
	if (!detail::save(*volume, std::move(before))) {
		return Change::FAILED;
	}
	detail::publish();
	return Change::DONE;
}

Change remove(const std::string_view path)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::edit_lock};
	auto *const volume = detail::volume_of(path);
	if (volume == nullptr) {
		return Change::NOT_A_LINK;
	}
	auto before = volume->links;
	if (std::erase_if(volume->links, [path](const detail::Link &link) { return link.path == path; }) == 0) {
		return Change::NOT_A_LINK;
	}
	if (!detail::save(*volume, std::move(before))) {
		return Change::FAILED;
	}
	detail::publish();
	return Change::DONE;
}

Change rename(const std::string_view from, const std::string_view to)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::edit_lock};
	auto *const volume = detail::volume_of(from);
	if (volume == nullptr) {
		return Change::NOT_A_LINK;
	}
	const auto moved = std::ranges::find(volume->links, from, &detail::Link::path);
	if (moved == volume->links.end()) {
		return Change::NOT_A_LINK;
	}
	if (detail::volume_of(to) != volume || detail::in_volume(*volume, to).empty()) {
		return Change::NOT_ON_VOLUME;
	}
	if (from == to) {
		return Change::DONE;
	}
	Listed entry;
	if (detail::status_without_links(to, entry)) {
		return Change::EXISTS;
	}
	const auto directory = detail::directory_of(to);
	if (!(detail::status_without_links(directory, entry) && entry.type == Type::DIRECTORY)) {
		return Change::NO_DIRECTORY;
	}
	auto before = volume->links;
	const auto written = moved->written;
	std::erase_if(volume->links, [from, to](const detail::Link &link) { return link.path == to || link.path == from; });
	volume->links.push_back(detail::Link{std::string{to}, detail::resolved(to, written), written});
	if (!detail::save(*volume, std::move(before))) {
		return Change::FAILED;
	}
	detail::publish();
	return Change::DONE;
}

void directory_renamed(const std::string_view from, const std::string_view to)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::edit_lock};
	auto *const volume = detail::volume_of(from);
	if (volume == nullptr || detail::volume_of(to) != volume) {
		return;
	}
	auto before = volume->links;
	bool is_changed = false;
	for (auto &link : volume->links) {
		if (const auto rest = detail::rest_after(link.path, from); rest && !rest->empty()) {
			link.path = std::string{to} + std::string{*rest};
			link.target = detail::resolved(link.path, link.written);
			is_changed = true;
		}
	}
	if (is_changed && detail::save(*volume, std::move(before))) {
		detail::publish();
	}
}

bool has_links_in(const std::string_view directory)
{
	if (detail::count.load(std::memory_order_acquire) == 0) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	for (const auto &link : *detail::table) {
		if (const auto rest = detail::rest_after(link.path, directory); rest && !rest->empty()) {
			return true;
		}
	}
	return false;
}

std::optional<std::string> target(const std::string_view path)
{
	if (detail::count.load(std::memory_order_acquire) == 0) {
		return std::nullopt;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	for (const auto &link : *detail::table) {
		if (link.path == path) {
			return link.written;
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
			entry = entry_of(link.path, link.written);
			return true;
		}
		--index;
	}
	return false;
}

} // namespace fs::links
