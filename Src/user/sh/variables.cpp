#include "variables.h"
#include "status.h"

#include "qos/runtime/environment.h"
#include "qos/runtime/paths.h"

namespace sh::variables {

std::optional<std::string> lookup(const std::string_view name)
{
	if (name == "?") {
		return std::to_string(status::last());
	}
	if (name == "PWD") {
		return qos::runtime::paths::working_directory();
	}
	return qos::runtime::environment::variable(name).value_or(std::string{});
}

} // namespace sh::variables
