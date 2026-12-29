// Who may change what in the file system (see permissions.h)
#include "permissions.h"
#include "mounts.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"

#include <cstdint>
#include <string_view>

namespace fs::permissions {

std::uint32_t caller_clearance()
{
	return programs::clearance(programs::current());
}

bool may_change(const std::string_view path)
{
	Entry entry;
	return !fs::status(path, entry) || entry.clearance >= caller_clearance();
}

bool may_change_directory_of(const std::string_view path)
{
	if (mounts::of_caller(path)) {
		return true;
	}
	const auto slash = path.rfind('/');
	const auto directory = slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
	Entry entry;
	return fs::status(directory, entry) && entry.type == Type::DIRECTORY && entry.clearance >= caller_clearance();
}

bool may_set(const std::uint32_t flags)
{
	return (flags & MODULE) == 0 || caller_clearance() <= programs::CLEARANCE_MODULES;
}

} // namespace fs::permissions
