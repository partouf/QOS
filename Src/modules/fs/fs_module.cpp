// The ring 0 module fs: files for programs (interface: qos/modules/fs.h).
// QKernel loads it from the file fs, after the module ata it imports from.
//
// The exports, and nothing else: every export first follows the links on
// the path (links.cpp), then looks it up in the calling program's mounts
// (mounts.cpp, Docs/FsLayers.md); under a
// mount point its layer answers (layer.h, the *_layer.cpp files), anywhere else the disk (disk.cpp:
// the QOS file system QOS booted from, from an ATA disk or from memory,
// or a FAT volume on another disk). Without a disk init() fails and the
// module isn't installed (QKernel loads its other modules and the
// programs through fs).
#include "call_log.h"
#include "deprecated.h"
#include "layers/device_layer.h"
#include "disk.h"
#include "ended_programs.h"
#include "layers/layer.h"
#include "links.h"
#include "local_sockets/local_sockets.h"
#include "locks.h"
#include "mounts.h"
#include "permissions.h"
#include "layers/removable_layer.h"
#include "layers/stream_layer.h"
#include "mount_lines.h"
#include "volume_mounts.h"

#include "qos/abi/module_api.h"
#include "qos/config_reader.h"
#include "qos/memory.h"
#include "qos/modules/fs.h"
#include "qos/modules/debug.h"
#include "qos/modules/programs.h"

#include <algorithm>
#include <limits>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs::detail {

std::uint32_t init(const qos::module_api::Environment &environment)
{
	volume_mounts::start();
	if (!disk::attach(environment)) {
		return 1;
	}
	if (!mounts::mount_for_everyone(STREAMS, layers::stream_layer())) {
		return 1;
	}
	volume_mounts::mount_configured();
	links::reload();	// a link may be in a directory of a volume
	if (!volume_mounts::start_committing()) {
		debug::print("fs: no background work: changes to ext4 volumes wait for their unmount or a restart\n");
	}
	if (!locks::start()) {
		debug::print("fs: no topic for file locks: nobody waiting for one is woken\n");
	}
	if (!ended_programs::start()) {
		debug::print("fs: programs aren't seen to end: their socket handles and file locks stay\n");
	}
	return 0;
}

// The name of the stream at path ("streams/NAME"); empty if it can't be one
std::string_view stream_at(const std::string_view path)
{
	return path.starts_with(STREAMS) && path.size() > STREAMS.size() && path[STREAMS.size()] == '/'
		? path.substr(STREAMS.size() + 1) : std::string_view{};
}

// A struct into a program's buffer (which need not be aligned); false if
// the buffer isn't one
template <typename Struct>
bool put(const Struct &value, const std::span<char> out)
{
	if (out.size() != sizeof(Struct)) {
		return false;
	}
	memcpy(out.data(), &value, sizeof(value));
	return true;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"	// for the programs that still use them

constexpr std::size_t OLD_ENTRY_SIZE = sizeof(Entry32);
static_assert(OLD_ENTRY_SIZE == 20 && OLD_ENTRY_SIZE != sizeof(Entry));

bool put_old_entry(const Entry &entry, const std::span<char> out)
{
	const auto size = static_cast<std::uint32_t>(std::min<std::uint64_t>(entry.size, std::numeric_limits<std::uint32_t>::max()));
	return put(Entry32{entry.type, size, entry.flags, entry.name_length, entry.clearance}, out);
}

constexpr auto READ_32 = qos::module_api::export_function<
	static_cast<std::uint32_t (*)(std::string_view, std::uint32_t, std::span<char>)>(fs::read)>("read");
constexpr auto WRITE_32 = qos::module_api::export_function<
	static_cast<std::uint32_t (*)(std::string_view, std::uint32_t, std::span<const char>)>(fs::write)>("write");
constexpr auto TRUNCATE_32 = qos::module_api::export_function<
	static_cast<bool (*)(std::string_view, std::uint32_t)>(fs::truncate)>("truncate");

#pragma GCC diagnostic pop

// listed as an Entry (or an old program's) into out (exactly its size),
// its name into name as far as it reaches
bool put_listed(const Listed &listed, const std::span<char> out, const std::span<char> name)
{
	const Entry entry{listed.type, listed.flags, listed.size, static_cast<std::uint32_t>(listed.name.size()), listed.clearance};
	if (!(out.size() == OLD_ENTRY_SIZE ? put_old_entry(entry, out) : put(entry, out))) {
		return false;
	}
	memcpy(name.data(), listed.name.data(), std::min(name.size(), listed.name.size()));
	return true;
}

bool find(std::string_view path, Listed &result);

} // namespace fs::detail

bool fs::exists(const std::string_view path)
{
	Entry entry;
	return fs::status(path, entry);
}

// What path (links followed as the caller wants) names: the root, a
// directory or a file, a link itself
bool fs::detail::find(const std::string_view path, Listed &result)
{
	if (const auto link_target = links::target(path)) {
		result = links::entry_of(path, *link_target);
		return true;
	}
	const auto mounted = mounts::of_caller(path);
	if (!mounted) {
		return disk::status(path, result);
	}
	if (!mounted->layer->status(mounted->program, mounted->relative, result)) {
		return false;
	}
	if (mounted->relative.empty()) {	// the mount point: named as the path's last part
		const auto ownership = result.ownership;
		result = layers::entry_named(layers::name_of(path), result.type, NO_SIZE);
		result.ownership = ownership;
	}
	return true;
}

// What path names, as an Entry (false if nothing)
bool fs::status(const std::string_view given, const std::span<char> out, const std::span<char> name)
{
	if (out.size() != sizeof(Entry) && out.size() != detail::OLD_ENTRY_SIZE) {
		return false;
	}
	const links::Followed followed{given, links::Last::KEEP};
	Listed result;
	return detail::find(followed.path(), result) && detail::put_listed(result, out, name);
}

bool fs::ownership(const std::string_view given, const std::span<char> out)
{
	const links::Followed followed{given, links::Last::KEEP};
	Listed result;
	return detail::find(followed.path(), result) && result.ownership && detail::put(*result.ownership, out);
}

fs::OwnershipResult fs::set_ownership(const std::string_view given, const std::span<const char> wanted)
{
	Ownership ownership;
	if (wanted.size() != sizeof(ownership)) {
		return OwnershipResult::FAILED;
	}
	memcpy(&ownership, wanted.data(), sizeof(ownership));
	const links::Followed followed{given, links::Last::KEEP};
	const auto path = followed.path();
	if (const auto mounted = mounts::of_caller(path); mounted && !links::target(path)) {
		const auto result = mounted->layer->set_ownership(mounted->relative, ownership);
		if (result != OwnershipResult::NOT_KEPT) {
			return result;
		}
	}
	return fs::exists(path) ? OwnershipResult::NOT_KEPT : OwnershipResult::NOT_FOUND;
}

fs::AccessResult fs::access(const std::string_view given, const std::uint32_t wanted)
{
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto path = followed.path();
	if (const auto mounted = mounts::of_caller(path)) {
		return mounted->layer->access(mounted->program, mounted->relative, wanted);
	}
	Listed entry;
	if (!disk::status(path, entry)) {
		return AccessResult::NOT_FOUND;
	}
	const bool may_write = entry.clearance >= permissions::caller_clearance() && (entry.flags & CORE) == 0;
	return ((wanted & MAY_WRITE) == 0 || may_write) && ((wanted & MAY_EXECUTE) == 0 || layers::is_executable(entry))
		? AccessResult::ALLOWED : AccessResult::REFUSED;
}

std::uint32_t fs::modified(const std::string_view given)
{
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto path = followed.path();
	Listed result;
	if (const auto mounted = mounts::of_caller(path)) {
		return mounted->layer->status(mounted->program, mounted->relative, result) ? result.modified : 0;
	}
	return disk::status(path, result) ? result.modified : 0;
}

std::uint64_t fs::size(const std::string_view given)
{
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto path = followed.path();
	if (const auto mounted = mounts::of_caller(path)) {
		Listed entry;
		return mounted->layer->status(mounted->program, mounted->relative, entry) && entry.type == Type::REGULAR
			? entry.size : NO_SIZE;
	}
	return disk::size(path);
}

std::uint32_t fs::read(const std::string_view given, const std::uint64_t offset, const std::span<char> buffer)
{
	const auto piece = buffer.first(std::min<std::size_t>(buffer.size(), MOST_AT_ONCE));
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto path = followed.path();
	if (const auto mounted = mounts::of_caller(path)) {
		return mounted->layer->read(mounted->program, mounted->relative, offset, piece);
	}
	return disk::read(path, offset, piece);
}

std::uint32_t fs::write(const std::string_view given, const std::uint64_t offset, const std::span<const char> data)
{
	const auto piece = data.first(std::min<std::size_t>(data.size(), MOST_AT_ONCE));
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto path = followed.path();
	if (!permissions::may_change(path)) {
		return FAILED;
	}
	if (const auto mounted = mounts::of_caller(path)) {
		return mounted->layer->write(mounted->program, mounted->relative, offset, piece);
	}
	return disk::write(path, offset, piece);
}

bool fs::create(const std::string_view given)
{
	return create_for(given, permissions::caller_clearance());
}

bool fs::create_for(const std::string_view given, const std::uint32_t clearance)
{
	if (clearance < permissions::caller_clearance() || clearance > programs::CLEARANCE_LOWEST) {
		return false;
	}
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto path = followed.path();
	if (!permissions::may_change_directory_of(path)) {
		return false;
	}
	if (const auto mounted = mounts::of_caller(path)) {
		return mounted->layer->create(mounted->program, mounted->relative);
	}
	return disk::create(path, clearance);
}

bool fs::make_directory(const std::string_view given)
{
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto path = followed.path();
	if (!permissions::may_change_directory_of(path)) {
		return false;
	}
	if (const auto mounted = mounts::of_caller(path)) {
		return mounted->layer->make_directory(mounted->program, mounted->relative);
	}
	return disk::make_directory(path);
}

bool fs::truncate(const std::string_view given, const std::uint64_t size)
{
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto path = followed.path();
	if (!permissions::may_change(path)) {
		return false;
	}
	if (const auto mounted = mounts::of_caller(path)) {
		return mounted->layer->truncate(mounted->program, mounted->relative, size);
	}
	return disk::truncate(path, size);
}

bool fs::remove(const std::string_view given)
{
	const links::Followed followed{given, links::Last::KEEP};
	const auto path = followed.path();
	if (!permissions::may_change(path) || !permissions::may_change_directory_of(path)) {
		return false;
	}
	// a link on a volume: the link goes; a directory with links in it isn't empty
	if (const auto removed = links::remove(path); removed != links::Change::NOT_A_LINK) {
		return removed == links::Change::DONE;
	}
	if (links::has_links_in(path)) {
		return false;
	}
	if (const auto mounted = mounts::of_caller(path)) {
		return mounted->layer->remove(mounted->program, mounted->relative);
	}
	return disk::remove(path);
}

// Within one layer, or within the disk; not from one to the other
bool fs::rename(const std::string_view given_from, const std::string_view given_to)
{
	const links::Followed followed_from{given_from, links::Last::KEEP};
	const links::Followed followed_to{given_to, links::Last::KEEP};
	const auto from = followed_from.path();
	const auto to = followed_to.path();
	if (!permissions::may_change(from) || !permissions::may_change(to) || !permissions::may_change_directory_of(from)
		|| !permissions::may_change_directory_of(to)) {
		return false;
	}
	const auto mounted_from = mounts::of_caller(from);
	const auto mounted_to = mounts::of_caller(to);
	if (mounted_from || mounted_to) {
		if (!mounted_from || !mounted_to || mounted_from->layer != mounted_to->layer) {
			return false;
		}
		// a link on a volume moves as itself; a file at the new path goes first, as on Linux
		auto moved = links::rename(from, to);
		if (moved == links::Change::EXISTS) {
			Listed there;
			if (!mounted_to->layer->status(mounted_to->program, mounted_to->relative, there) || there.type == Type::DIRECTORY
				|| !mounted_to->layer->remove(mounted_to->program, mounted_to->relative)) {
				return false;
			}
			moved = links::rename(from, to);
		}
		if (moved != links::Change::NOT_A_LINK) {
			return moved == links::Change::DONE;
		}
		// a file or directory renamed over a link: the link goes
		if (const auto replaced = links::remove(to);
			replaced != links::Change::NOT_A_LINK && replaced != links::Change::DONE) {
			return false;
		}
		if (!mounted_from->layer->rename(mounted_from->program, mounted_from->relative, mounted_to->relative)) {
			return false;
		}
		links::directory_renamed(from, to);	// the links in it, if it is a directory with some
		return true;
	}
	return disk::rename(from, to);
}

fs::LinkResult fs::make_link(const std::string_view given, const std::string_view target)
{
	if (target.empty() || target.find_first_of(std::string_view{"\t\n\0", 3}) != std::string_view::npos) {
		return LinkResult::BAD_TARGET;
	}
	const links::Followed followed{given, links::Last::KEEP};
	const auto path = followed.path();
	if (!permissions::may_change_directory_of(path)) {
		return LinkResult::REFUSED;
	}
	if (links::target(path)) {
		return LinkResult::EXISTS;	// one of the system's
	}
	if (const auto mounted = mounts::of_caller(path)) {
		if (const auto result = mounted->layer->make_link(mounted->relative, target); result != LinkResult::NOT_ON_VOLUME) {
			return result;
		}
	}
	switch (links::make(path, target)) {
	case links::Change::DONE: return LinkResult::MADE;
	case links::Change::EXISTS: return LinkResult::EXISTS;
	case links::Change::NO_DIRECTORY: return LinkResult::NO_DIRECTORY;
	case links::Change::NOT_ON_VOLUME:
	case links::Change::NOT_A_LINK: return LinkResult::NOT_ON_VOLUME;
	case links::Change::FAILED: return LinkResult::REFUSED;
	}
	return LinkResult::REFUSED;
}

// A directory's entries: its own (of a layer under a mount point, else of
// the disk), then its links; the root lists the caller's mount points after
// those
bool fs::entry(const std::string_view given, const std::uint32_t index, const std::span<char> out, const std::span<char> name)
{
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto directory = followed.path();
	const auto mounted = mounts::of_caller(directory);
	const auto own_entry = [&mounted, directory](const std::uint32_t at, Listed &entry) {
		return mounted ? mounted->layer->entry(mounted->program, mounted->relative, at, entry)
			: disk::entry(directory, at, entry);
	};
	Listed result;
	if (own_entry(index, result)) {
		return detail::put_listed(result, out, name);
	}
	std::uint32_t disk_entries = 0;	// past its own: how many it has, then its links
	while (own_entry(disk_entries, result)) {
		++disk_entries;
	}
	if (index < disk_entries) {
		return false;	// gone meanwhile
	}
	if (links::entry(directory, index - disk_entries, result)) {
		return detail::put_listed(result, out, name);
	}
	if (!directory.empty()) {
		return false;
	}
	std::uint32_t link_entries = 0;
	while (links::entry(directory, link_entries, result)) {
		++link_entries;
	}
	return index >= disk_entries + link_entries
		&& mounts::point_entry(programs::current(), index - disk_entries - link_entries, result)
		&& detail::put_listed(result, out, name);
}

bool fs::set_flags(const std::string_view given, const std::uint32_t flags)
{
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto path = followed.path();
	if ((flags & ~(EXECUTABLE | MODULE)) != 0 || !permissions::may_change(path) || !permissions::may_set(flags)) {
		return false;
	}
	if (const auto mounted = mounts::of_caller(path)) {
		return mounted->layer->set_flags(mounted->program, mounted->relative, flags);
	}
	return disk::set_flags(path, flags);
}

// The volume path is on: a mount point's layer, else the disk's root
bool fs::space(const std::string_view given, const std::span<char> out)
{
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto path = followed.path();
	Space space{};
	if (const auto mounted = mounts::of_caller(path)) {
		return mounted->layer->space(mounted->program, space) && detail::put(space, out);
	}
	Listed entry;
	return disk::status(path, entry) && disk::space(space) && detail::put(space, out);
}

bool fs::mount_point(const std::uint32_t index, const std::span<char> out, const std::span<char> name)
{
	mounts::forget_ended();
	Listed entry;
	return mounts::point_entry(programs::current(), index, entry) && detail::put_listed(entry, out, name);
}

bool fs::root(const std::span<char> out)
{
	return detail::put(disk::root(), out);
}

bool fs::root_sectors(const std::uint32_t lba, const std::span<char> out)
{
	return disk::root_sectors(lba, out);
}

fs::KernelReplacement fs::replace_kernel(const std::span<const char> image)
{
	return disk::replace_kernel(image);
}

bool fs::mount(const std::string_view point, const std::uint32_t layer)
{
	mounts::forget_ended();
	const bool done = mounts::mount(programs::current(), point, static_cast<Layer>(layer));
	call_log::call("mount", point, {}, done ? "done" : "refused");
	return done;
}

// The links of LINKS_FILE, then those of the layers: on the disk nothing is one
std::uint32_t fs::target(const std::string_view given, const std::span<char> out)
{
	const links::Followed followed{given, links::Last::KEEP};
	const auto path = followed.path();
	if (const auto link_target = links::target(path)) {
		memcpy(out.data(), link_target->data(), std::min(out.size(), link_target->size()));
		return static_cast<std::uint32_t>(link_target->size());
	}
	const auto mounted = mounts::of_caller(path);
	return mounted ? mounted->layer->target(mounted->program, mounted->relative, out) : FAILED;
}

bool fs::inherit(const std::uint32_t program, const std::uint32_t from)
{
	mounts::forget_ended();
	if (!streams::inherit_holds(program, from)) {
		return false;
	}
	if (!mounts::inherit(program, from)) {
		streams::forget_holds(program);
		return false;
	}
	return local_sockets::inherit(program, from);
}

bool fs::connect(const std::string_view path, const std::uint32_t end)
{
	return end <= static_cast<std::uint32_t>(StreamEnd::WRITER)
		&& streams::connect(programs::current(), detail::stream_at(path), static_cast<StreamEnd>(end));
}

bool fs::hold(const std::string_view path, const std::uint32_t end)
{
	mounts::forget_ended();
	return end <= static_cast<std::uint32_t>(StreamEnd::WRITER)
		&& streams::hold(programs::current(), detail::stream_at(path), static_cast<StreamEnd>(end));
}

void fs::let_go(const std::string_view path, const std::uint32_t end)
{
	if (end <= static_cast<std::uint32_t>(StreamEnd::WRITER)) {
		streams::let_go(programs::current(), detail::stream_at(path), static_cast<StreamEnd>(end));
	}
}

void fs::disconnect(const std::string_view path, const std::uint32_t end)
{
	if (end <= static_cast<std::uint32_t>(StreamEnd::WRITER)) {
		streams::disconnect(detail::stream_at(path), static_cast<StreamEnd>(end));
	}
}

bool fs::add_device(const std::string_view name, const std::uintptr_t write)
{
	return layers::add_device(name, write);
}

bool fs::add_disk(const std::span<const char> bytes)
{
	RemovableDisk disk;
	if (bytes.size() != sizeof(disk)) {
		return false;
	}
	memcpy(&disk, bytes.data(), sizeof(disk));
	return layers::add_disk(disk);
}

fs::MountResult fs::mount_volume(const std::string_view point, const std::string_view partition)
{
	mounts::forget_ended();
	std::string line{point};
	line += ' ';
	line += partition;
	qos::config::Reader words{line};
	if (!words.next_line()) {
		return MountResult::BAD_LINE;
	}
	const auto request = mount_lines::request_of(words);
	if (!request || request->point != point) {
		return MountResult::BAD_LINE;
	}
	const auto result = volume_mounts::mount(*request, VolumeOrigin::COMMAND);
	if (result == MountResult::DONE) {
		links::reload();	// those in its directories
	}
	return result;
}

fs::MountResult fs::unmount_volume(const std::string_view point)
{
	mounts::forget_ended();
	return volume_mounts::unmount(point);
}

bool fs::commit_all()
{
	return volume_mounts::commit_all();
}

bool fs::mounted_volume(const std::uint32_t index, const std::span<char> out, const std::span<char> name,
	const std::span<char> id)
{
	MountedVolume volume;
	return volume_mounts::listed(index, volume, name, id) && detail::put(volume, out);
}

std::uint32_t fs::reload_links()
{
	const auto count = links::reload();
	call_log::call("reload_links", LINKS_FILE, {}, "done");
	return count;
}

bool fs::unmount(const std::string_view point)
{
	mounts::forget_ended();
	const bool done = mounts::unmount(programs::current(), point);
	call_log::call("unmount", point, {}, done ? "done" : "refused");
	return done;
}

namespace fs::detail {

// A handle or struct into the caller's buffer (which need not be aligned)
// when result is 0; result, or SocketError::BAD_NAME + 1 if the buffer isn't one
template <typename Value>
std::uint32_t given_back(const std::uint32_t result, const Value &value, const std::span<char> out)
{
	if (result == 0) {
		memcpy(out.data(), &value, sizeof(value));
	}
	return result;
}

constexpr std::uint32_t WRONG_BUFFER = static_cast<std::uint32_t>(SocketError::BAD_NAME) + 1;

} // namespace fs::detail

std::uint32_t fs::listen(const std::string_view name, const std::span<char> listener)
{
	::sockets::Listener made{};
	return listener.size() != sizeof(made) ? detail::WRONG_BUFFER
		: detail::given_back(local_sockets::listen(programs::current(), name, made), made, listener);
}

std::uint32_t fs::open_socket(const std::string_view name, const std::span<char> stream)
{
	::sockets::Stream made{};
	return stream.size() != sizeof(made) ? detail::WRONG_BUFFER
		: detail::given_back(local_sockets::open(programs::current(), name, made), made, stream);
}

std::uint32_t fs::accept(const ::sockets::Listener listener, const std::span<char> accepted)
{
	Accepted taken{};
	return accepted.size() != sizeof(taken) ? detail::WRONG_BUFFER
		: detail::given_back(local_sockets::accept(programs::current(), listener, taken), taken, accepted);
}

std::uint32_t fs::send(const ::sockets::Stream stream, const std::span<const std::byte> data)
{
	return local_sockets::send(programs::current(), stream, data, {});
}

std::uint32_t fs::receive(const ::sockets::Stream stream, const std::span<std::byte> buffer)
{
	std::uint32_t dropped = 0;
	return local_sockets::receive(programs::current(), stream, buffer, {}, dropped);
}

std::uint32_t fs::send_passing(const ::sockets::Stream stream, const std::span<const std::byte> data, const std::span<const char> passed)
{
	if (passed.size() % sizeof(Passed) != 0) {
		return NOT_PASSED;
	}
	std::vector<Passed> copy(passed.size() / sizeof(Passed));	// the caller's buffer need not be aligned
	memcpy(copy.data(), passed.data(), passed.size());
	return local_sockets::send(programs::current(), stream, data, copy);
}

std::uint32_t fs::receive_passing(const ::sockets::Stream stream, const std::span<std::byte> buffer, const std::span<char> passed,
	const std::span<char> count)
{
	std::uint32_t riding = 0;
	if (passed.size() % sizeof(Passed) != 0 || count.size() != sizeof(riding)) {
		return FAILED;
	}
	std::vector<Passed> taken(passed.size() / sizeof(Passed));
	const auto result = local_sockets::receive(programs::current(), stream, buffer, taken, riding);
	memcpy(passed.data(), taken.data(), std::min<std::size_t>(riding, taken.size()) * sizeof(Passed));
	memcpy(count.data(), &riding, sizeof(riding));
	return result;
}

bool fs::close_socket(const ::sockets::Stream stream)
{
	return local_sockets::close(programs::current(), stream);
}

bool fs::close_listener(const ::sockets::Listener listener)
{
	return local_sockets::close(programs::current(), listener);
}

std::uint32_t fs::wait_sockets(const std::span<char> things, const std::uint32_t timeout_ms)
{
	if (things.size() % sizeof(::sockets::WaitFor) != 0) {
		return FAILED;
	}
	std::vector<::sockets::WaitFor> copy(things.size() / sizeof(::sockets::WaitFor));	// the caller's buffer need not be aligned
	memcpy(copy.data(), things.data(), things.size());
	const auto count = local_sockets::wait(programs::current(), copy, timeout_ms);
	memcpy(things.data(), copy.data(), things.size());
	return count;
}

std::uint32_t fs::watch_sockets(const std::span<const char> things)
{
	std::vector<::sockets::WaitFor> copy(things.size() / sizeof(::sockets::WaitFor));
	memcpy(copy.data(), things.data(), copy.size() * sizeof(::sockets::WaitFor));
	return local_sockets::watch(programs::current(), copy);
}

void fs::unwatch_sockets()
{
	local_sockets::unwatch(programs::current());
}

namespace fs::detail {

// A LockRequest from the caller's buffer, which need not be aligned
std::optional<LockRequest> request_in(const std::span<const char> given)
{
	LockRequest request{};
	if (given.size() != sizeof(request)) {
		return std::nullopt;
	}
	memcpy(&request, given.data(), sizeof(request));
	return request;
}

// fs::lock, fs::wait_for_lock and fs::test_lock: the request and answer
// through the caller's buffers, the file the path leads to; call is
// LockResult(program, file, request, answer)
template <typename LockCall>
LockResult with_lock_buffers(const LockCall &call, const std::string_view path, const std::span<const char> given,
	const std::span<char> out)
{
	const auto request = request_in(given);
	if (!request || out.size() != sizeof(LockAnswer)) {
		return LockResult::BAD_REQUEST;
	}
	const auto file = locks::file_of(path);
	if (!file) {
		return LockResult::NOT_A_FILE;
	}
	LockAnswer answer{};
	const auto result = call(programs::current(), *file, *request, answer);
	put(answer, out);
	return result;
}

} // namespace fs::detail

fs::LockResult fs::lock(const std::string_view path, const std::span<const char> request, const std::span<char> answer)
{
	return detail::with_lock_buffers(locks::lock, path, request, answer);
}

fs::LockResult fs::wait_for_lock(const std::string_view path, const std::span<const char> request, const std::span<char> answer,
	const std::uint32_t timeout_ms)
{
	const auto wait = [timeout_ms](const std::uint32_t program, const std::string &file, const LockRequest &wanted,
		LockAnswer &given) { return locks::wait(program, file, wanted, given, timeout_ms); };
	return detail::with_lock_buffers(wait, path, request, answer);
}

fs::LockResult fs::test_lock(const std::string_view path, const std::span<const char> request, const std::span<char> answer)
{
	return detail::with_lock_buffers(locks::test, path, request, answer);
}

std::uint32_t fs::release_locks(const std::string_view path, const std::span<const char> owner)
{
	std::uint64_t id = 0;
	if (owner.size() != sizeof(id)) {
		return 0;
	}
	memcpy(&id, owner.data(), sizeof(id));
	if (path.empty()) {
		return locks::release(programs::current(), std::nullopt, id);
	}
	const auto file = locks::file_of(path);
	return file ? locks::release(programs::current(), file, id) : 0;
}

namespace fs::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<fs::exists>("exists"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::span<char>, std::span<char>)>(fs::status)>("status"),
	qos::module_api::export_function<fs::modified>("modified"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::span<char>)>(fs::ownership)>("ownership"),
	qos::module_api::export_function<static_cast<fs::OwnershipResult (*)(std::string_view, std::span<const char>)>(fs::set_ownership)>("set_ownership"),
	qos::module_api::export_function<fs::access>("access"),
	qos::module_api::export_function<fs::size>("size"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::string_view, std::uint64_t, std::span<char>)>(fs::read)>("read"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::string_view, std::uint64_t, std::span<const char>)>(fs::write)>("write"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::span<char>, std::span<char>)>(fs::entry)>("entry"),
	qos::module_api::export_function<fs::create>("create"),
	qos::module_api::export_function<fs::create_for>("create_for", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<fs::make_directory>("make_directory"),
	qos::module_api::export_function<fs::remove>("remove"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint64_t)>(fs::truncate)>("truncate"),
	READ_32,
	WRITE_32,
	TRUNCATE_32,
	qos::module_api::export_function<fs::rename>("rename"),
	qos::module_api::export_function<fs::set_flags>("set_flags"),
	qos::module_api::export_function<static_cast<bool (*)(std::span<char>)>(fs::root)>("root"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::span<char>)>(fs::space)>("space"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>, std::span<char>)>(fs::mount_point)>(
		"mount_point"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t)>(fs::mount)>("mount"),
	qos::module_api::export_function<fs::unmount>("unmount"),
	qos::module_api::export_function<fs::inherit>("inherit", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<fs::target>("target"),
	qos::module_api::export_function<fs::reload_links>("reload_links"),
	qos::module_api::export_function<fs::make_link>("make_link"),
	qos::module_api::export_function<fs::add_device>("add_device", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::span<const char>)>(fs::add_disk)>("add_disk",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<fs::connect>("connect", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<fs::disconnect>("disconnect", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<fs::hold>("hold"),
	qos::module_api::export_function<fs::let_go>("let_go"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::string_view, std::span<char>)>(fs::listen)>("listen"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::string_view, std::span<char>)>(fs::open_socket)>(
		"open_socket"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(::sockets::Listener, std::span<char>)>(fs::accept)>("accept"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(::sockets::Stream, std::span<const std::byte>)>(fs::send)>("send"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(::sockets::Stream, std::span<std::byte>)>(fs::receive)>("receive"),
	qos::module_api::export_function<fs::send_passing>("send_passing"),
	qos::module_api::export_function<fs::receive_passing>("receive_passing"),
	qos::module_api::export_function<fs::close_socket>("close_socket"),
	qos::module_api::export_function<fs::close_listener>("close_listener"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<char>, std::uint32_t)>(fs::wait_sockets)>(
		"wait_sockets"),
	qos::module_api::export_function<fs::watch_sockets>("watch_sockets", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<fs::unwatch_sockets>("unwatch_sockets", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<fs::LockResult (*)(std::string_view, std::span<const char>, std::span<char>)>(
		fs::lock)>("lock"),
	qos::module_api::export_function<static_cast<fs::LockResult (*)(std::string_view, std::span<const char>, std::span<char>)>(
		fs::test_lock)>("test_lock"),
	qos::module_api::export_function<static_cast<fs::LockResult (*)(std::string_view, std::span<const char>, std::span<char>,
		std::uint32_t)>(fs::wait_for_lock)>("wait_for_lock"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::string_view, std::span<const char>)>(
		fs::release_locks)>("release_locks"),
	qos::module_api::export_function<fs::root_sectors>("root_sectors",
		qos::module_api::up_to_clearance(programs::CLEARANCE_DAEMONS)),
	qos::module_api::export_function<fs::mount_volume>("mount_volume",
		qos::module_api::up_to_clearance(programs::CLEARANCE_PRIVILEGED_USERS)),
	qos::module_api::export_function<fs::unmount_volume>("unmount_volume",
		qos::module_api::up_to_clearance(programs::CLEARANCE_PRIVILEGED_USERS)),
	qos::module_api::export_function<fs::commit_all>("commit_all",
		qos::module_api::up_to_clearance(programs::CLEARANCE_PRIVILEGED_USERS)),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>, std::span<char>, std::span<char>)>(
		fs::mounted_volume)>("mounted_volume"),
	qos::module_api::export_function<fs::replace_kernel>("replace_kernel",
		qos::module_api::up_to_clearance(programs::CLEARANCE_MODULES)),
};

} // namespace fs::detail

QOS_MODULE("fs", fs::detail::EXPORTS, fs::detail::init);
