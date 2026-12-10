#include "variables.h"
#include "status.h"

#include <limits.h>
#include <stdlib.h>
#include <unistd.h>

namespace sh::variables {

std::optional<std::string> lookup(const std::string_view name)
{
	if (name == "?") {
		return std::to_string(status::last());
	}
	if (name == "PWD") {
		char buffer[PATH_MAX];
		return getcwd(buffer, sizeof buffer) != nullptr ? std::string{buffer} : std::string{"/"};
	}
	const char *value = getenv(std::string{name}.c_str());
	return value != nullptr ? std::string{value} : std::string{};
}

} // namespace sh::variables
