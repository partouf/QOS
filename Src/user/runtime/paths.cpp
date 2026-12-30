// Paths for user programs (qos/runtime/paths.h)
#include "qos/runtime/paths.h"

#include "qos/modules/fs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/program.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// Not in every module fs these programs run on
namespace fs {
[[gnu::weak, gnu::nodirect_extern_access]] AccessResult access(std::string_view path, std::uint32_t wanted);
} // namespace fs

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

fs::AccessResult access(const std::string_view path, const std::uint32_t wanted)
{
	constexpr fs::AccessResult (*FS_ACCESS)(std::string_view, std::uint32_t) = fs::access;
	if (FS_ACCESS != nullptr) {
		return fs::access(path, wanted);
	}
	fs::Entry entry;
	if (!fs::status(path, entry)) {
		return fs::AccessResult::NOT_FOUND;
	}
	const bool may_write = entry.clearance >= clearance() && (entry.flags & fs::CORE) == 0;
	const bool may_execute = entry.type == fs::Type::DIRECTORY || (entry.flags & fs::EXECUTABLE) != 0;
	return ((wanted & fs::MAY_WRITE) == 0 || may_write) && ((wanted & fs::MAY_EXECUTE) == 0 || may_execute)
		? fs::AccessResult::ALLOWED : fs::AccessResult::REFUSED;
}

std::expected<void, DirectoryError> change_working_directory(const std::string_view path)
{
	if (path.empty()) {
		return std::unexpected{DirectoryError::NOT_FOUND};
	}
	const auto plain = fs_path(path);
	if (!plain.empty()) {	// the root is always there
		fs::Entry entry;
		if (!fs::status(plain, entry)) {
			return std::unexpected{access(plain, 0) == fs::AccessResult::REFUSED ? DirectoryError::NOT_ALLOWED : DirectoryError::NOT_FOUND};
		}
		if (entry.type != fs::Type::DIRECTORY) {
			return std::unexpected{DirectoryError::NOT_A_DIRECTORY};
		}
		if (access(plain, fs::MAY_EXECUTE) != fs::AccessResult::ALLOWED) {
			return std::unexpected{DirectoryError::NOT_ALLOWED};
		}
	}
	if (plain.size() + 1 > userenv::MAX_CWD) {
		return std::unexpected{DirectoryError::TOO_LONG};
	}
	if (!userenv::set_cwd(userenv_group(), "/" + plain)) {
		return std::unexpected{DirectoryError::NO_GROUP};
	}
	return {};
}

std::string_view describe(const DirectoryError error)
{
	switch (error) {
	case DirectoryError::NOT_FOUND: return "no such directory";
	case DirectoryError::NOT_A_DIRECTORY: return "not a directory";
	case DirectoryError::NOT_ALLOWED: return "not allowed";
	case DirectoryError::TOO_LONG: return "path too long";
	case DirectoryError::NO_GROUP: return "no environment group";
	}
	return "failed";
}

} // namespace qos::runtime::paths
