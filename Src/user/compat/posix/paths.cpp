// Paths of libposix (paths.h). The layers a POSIX program expects are
// mounted at its first path call, not at start: a program that never
// names a path (most of QOS's own) mounts nothing. A mount that fails
// (fs full) leaves the path on the disk, as before.
#include "paths.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/program.h"

#include <errno.h>

#include <string>
#include <string_view>

namespace qos::posix::paths::detail {

bool is_mounted = false;

// Docs/FsLayers.md: /tmp, files in memory, the program's own; /proc, the
// program itself (proc/self/exe); /dev, the devices (null, zero, urandom)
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

// path's first part if it is a mount point of the program's (tmp, proc,
// dev) or a volume of its own (data): two paths under different ones are
// on different volumes even when the kind is the same
std::string_view mount_of(const std::string_view path)
{
	const auto first = path.substr(0, path.find('/'));
	fs::Entry entry;
	for (std::uint32_t index = 0; fs::mount_point(index, entry); ++index) {
		if (std::string_view{entry.name, entry.name_length < sizeof(entry.name) ? entry.name_length : sizeof(entry.name)} == first) {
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

int why_not_made(const std::string_view path)
{
	const auto directory = detail::directory_of(path);
	if (directory.empty()) {
		return EACCES;	// the root holds only the core files and the directories
	}
	fs::Entry entry;
	if (!fs::status(directory, entry) || entry.type != fs::Type::DIRECTORY) {
		return ENOENT;
	}
	fs::Space space;
	if (fs::space(directory, space) && (space.kind == fs::VolumeKind::PROGRAM || space.kind == fs::VolumeKind::DEVICES)) {
		return EACCES;
	}
	return entry.group < qos::runtime::group() ? EACCES : ENOSPC;
}

bool are_on_different_volumes(const std::string_view a, const std::string_view b)
{
	// by their mount points, not by fs::space: that counts a FAT volume's
	// free clusters through its whole FAT (seconds on a slow disk)
	return fs::type(detail::directory_of(a)) == fs::Type::DIRECTORY && fs::type(detail::directory_of(b)) == fs::Type::DIRECTORY
		&& detail::mount_of(a) != detail::mount_of(b);
}

bool is_in_streams(const std::string_view path)
{
	return path.starts_with(fs::STREAMS) && path.size() > fs::STREAMS.size() && path[fs::STREAMS.size()] == '/';
}

bool follow(const std::string_view path, std::string &followed)
{
	followed = fs_path(path);
	for (int links = 0; links <= MAX_LINKS; ++links) {
		fs::Entry entry;
		if (!fs::status(followed, entry) || entry.type != fs::Type::LINK) {
			return true;
		}
		std::string target(entry.size, '\0');
		if (fs::target(followed, target) != entry.size) {
			return true;	// gone or changed meanwhile: left as it is, fs says what it is
		}
		followed = fs_path("/" + target);
	}
	return false;
}

} // namespace qos::posix::paths
