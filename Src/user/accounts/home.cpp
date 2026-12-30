#include "home.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"

#include <cstddef>

namespace accounts {

std::string make_home(const std::string &home)
{
	const auto path = qos::runtime::paths::fs_path(home);
	auto end = path.find('/');
	if (const auto first = path.substr(0, end); !fs::exists(first)) {
		return "there is no /" + first;
	}
	while (end != std::string::npos) {
		end = path.find('/', end + 1);
		const auto part = path.substr(0, end);
		if (!fs::exists(part) && !fs::make_directory(part)) {
			return "/" + part + " couldn't be made";
		}
	}
	return {};
}

} // namespace accounts
