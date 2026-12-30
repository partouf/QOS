// Paths of libposix (paths.h). The layers a POSIX program expects are
// mounted at its first path call, not at start: a program that never
// names a path (most of QOS's own) mounts nothing. A mount that fails
// (fs full) leaves the path on the disk, as before.
#include "files/paths.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/program.h"

#include <errno.h>

#include <string>
#include <string_view>
#include <utility>

namespace qos::posix::paths::detail {

bool is_mounted = false;

// Docs/FsLayers.md: /tmp, files in memory, the program's own; /proc, the
// program itself (proc/self/exe); /dev, the devices
void mount_layers()
{
	is_mounted = true;
	static_cast<void>(fs::mount("tmp", fs::Layer::MEMORY));	// if not: the path is the disk's, as before
	static_cast<void>(fs::mount("proc", fs::Layer::PROGRAM));
	static_cast<void>(fs::mount("dev", fs::Layer::DEVICES));
}

// The directory holding path ("etc" for "etc/hosts", the root "" for "hosts")
std::string_view directory_of(const std::string_view path)
{
	const auto slash = path.rfind('/');
	return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

bool is_directory(const std::string_view path)
{
	fs::Entry entry;
	return fs::status(path, entry) && entry.type == fs::Type::DIRECTORY;
}

// path's first part if it is a mount point of the program's (tmp, proc,
// dev) or a volume of its own (data): two paths under different ones are
// on different volumes even when the kind is the same
std::string_view mount_of(const std::string_view path)
{
	const auto first = path.substr(0, path.find('/'));
	fs::Entry entry;
	std::string name;
	for (std::uint32_t index = 0; fs::mount_point(index, entry, name); ++index) {
		if (name == first) {
			return first;
		}
	}
	return {};
}

} // namespace qos::posix::paths::detail

namespace qos::posix::paths {

std::string working_directory()
{
	return qos::runtime::paths::working_directory();
}

std::string fs_path(const std::string_view path)
{
	if (!detail::is_mounted) {
		detail::mount_layers();
	}
	return qos::runtime::paths::fs_path(path);
}

int why_missing(const std::string_view path)
{
	return qos::runtime::paths::access(path, 0) == fs::AccessResult::REFUSED ? EACCES : ENOENT;
}

int why_not_made(const std::string_view path)
{
	const auto directory = detail::directory_of(path);
	if (directory.empty()) {
		return EACCES;	// the root holds only the core files and the directories
	}
	fs::Entry entry;
	if (!fs::status(directory, entry)) {
		return why_missing(directory);
	}
	if (entry.type != fs::Type::DIRECTORY) {
		return ENOENT;
	}
	fs::Space space;
	if (fs::space(directory, space) && (space.kind == fs::VolumeKind::PROGRAM || space.kind == fs::VolumeKind::DEVICES)) {
		return EACCES;
	}
	return qos::runtime::paths::access(directory, fs::MAY_WRITE | fs::MAY_EXECUTE) == fs::AccessResult::ALLOWED ? ENOSPC : EACCES;
}

bool are_on_different_volumes(const std::string_view a, const std::string_view b)
{
	// by their mount points, not by fs::space: that counts a FAT volume's
	// free clusters through its whole FAT (seconds on a slow disk). The
	// directories are looked up only if those differ: mostly they don't
	const auto directory_of_a = detail::directory_of(a);
	const auto directory_of_b = detail::directory_of(b);
	return directory_of_a != directory_of_b && detail::mount_of(a) != detail::mount_of(b)
		&& detail::is_directory(directory_of_a) && detail::is_directory(directory_of_b);
}

bool is_in_streams(const std::string_view path)
{
	return path.starts_with(fs::STREAMS) && path.size() > fs::STREAMS.size() && path[fs::STREAMS.size()] == '/';
}

std::optional<Followed> follow(const std::string_view path)
{
	std::string followed = fs_path(path);
	for (int links = 0; links <= MAX_LINKS; ++links) {
		fs::Entry entry;
		if (!fs::status(followed, entry)) {
			return Followed{std::move(followed), std::nullopt};
		}
		if (entry.type != fs::Type::LINK) {
			return Followed{std::move(followed), entry};
		}
		std::string target(entry.size, '\0');
		if (fs::target(followed, target) != entry.size) {
			return Followed{std::move(followed), entry};	// gone or changed meanwhile: left as it is
		}
		// from the root, or (a link on a volume, as symlink made it) from the link's directory
		if (target.starts_with('/')) {
			followed = fs_path(target);
		} else {
			const auto slash = followed.rfind('/');
			followed = fs_path("/" + (slash == std::string::npos ? std::string{} : followed.substr(0, slash + 1)) + target);
		}
	}
	return std::nullopt;
}

} // namespace qos::posix::paths
