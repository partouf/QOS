#include "variables.h"
#include "status.h"

#include "qos/runtime/environment.h"
#include "qos/runtime/paths.h"

#include <vector>

namespace sh::variables::detail {

constinit std::vector<std::string> arguments;	// [0]: the script

std::string joined(const char between)
{
	std::string all;
	for (std::size_t i = 1; i < arguments.size(); ++i) {
		all += arguments[i];
		if (i + 1 < arguments.size()) {
			all += between;
		}
	}
	return all;
}

} // namespace sh::variables::detail

namespace sh::variables {

void set_arguments(const std::span<const std::string_view> path_and_arguments)
{
	detail::arguments.assign(path_and_arguments.begin(), path_and_arguments.end());
}

std::optional<std::string> lookup(const std::string_view name)
{
	if (name.size() == 1 && name[0] >= '0' && name[0] <= '9') {
		const auto index = static_cast<std::size_t>(name[0] - '0');
		return index < detail::arguments.size() ? detail::arguments[index] : std::string{};
	}
	if (name == "#") {
		return std::to_string(detail::arguments.empty() ? 0 : detail::arguments.size() - 1);
	}
	if (name == "*" || name == "@") {
		return detail::joined(name == "*" ? ' ' : '\0');
	}
	if (name == "?") {
		return std::to_string(status::last());
	}
	if (name == "PWD") {
		return qos::runtime::paths::working_directory();
	}
	return qos::runtime::environment::variable(name).value_or(std::string{});
}

} // namespace sh::variables
