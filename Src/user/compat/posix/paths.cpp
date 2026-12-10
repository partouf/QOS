// Paths of libposix (paths.h). The layers a POSIX program expects are
// mounted at its first path call, not at start: a program that never
// names a path (most of QOS's own) mounts nothing. A mount that fails
// (fs full) leaves the path on the disk, as before.
#include "paths.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"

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
