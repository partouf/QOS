// Paths of libposix (paths.h). The layers a POSIX program expects are
// mounted at its first path call, not at start: a program that never
// names a path (most of QOS's own) mounts nothing. A mount that fails
// (fs full) leaves the path on the disk, as before.
#include "paths.h"

#include "qos/modules/fs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/program.h"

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

// The parts of path, each '/'-separated one, appended to result (a path
// as fs takes it): "." skipped, ".." takes the last part off
void append_parts(const std::string_view path, std::string &result)
{
	std::size_t at = 0;
	while (at <= path.size()) {
		const auto slash = path.find('/', at);
		const auto end = slash == std::string_view::npos ? path.size() : slash;
		const auto part = path.substr(at, end - at);
		if (part == "..") {
			const auto last = result.rfind('/');
			result.erase(last == std::string::npos ? 0 : last);
		} else if (!part.empty() && part != ".") {
			if (!result.empty()) {
				result += '/';
			}
			result += part;
		}
		at = end + 1;
	}
}

} // namespace qos::posix::paths::detail

namespace qos::posix::paths {

std::string working_directory()
{
	const auto group = qos::runtime::userenv_group();
	std::string cwd(64, '\0');
	for (;;) {
		const auto size = userenv::get_cwd(group, cwd);
		if (size == userenv::FAILED) {
			return "/";
		}
		if (size <= cwd.size()) {
			cwd.resize(size);
			return cwd;
		}
		cwd.resize(size);	// longer than thought: again, in a buffer that fits
	}
}

std::string fs_path(const std::string_view path)
{
	if (!detail::is_mounted) {
		detail::mount_layers();
	}
	std::string result;
	if (!path.starts_with('/')) {
		detail::append_parts(working_directory(), result);
	}
	detail::append_parts(path, result);
	return result;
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
