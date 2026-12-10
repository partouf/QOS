// Paths for user programs (qos/runtime/paths.h)
#include "qos/runtime/paths.h"

#include "qos/modules/userenv.h"
#include "qos/runtime/program.h"

#include <cstddef>

namespace qos::runtime::paths::detail {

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

} // namespace qos::runtime::paths::detail

namespace qos::runtime::paths {

std::string working_directory()
{
	const auto group = userenv_group();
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
	std::string result;
	if (!path.starts_with('/')) {
		detail::append_parts(working_directory(), result);
	}
	detail::append_parts(path, result);
	return result;
}

} // namespace qos::runtime::paths
