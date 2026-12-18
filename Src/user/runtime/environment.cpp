// The environment variables of user programs (qos/runtime/environment.h)
#include "qos/runtime/environment.h"

#include "qos/modules/userenv.h"
#include "qos/runtime/program.h"

#include <cstddef>

namespace qos::runtime::environment::detail {

// The group's variables, "key=value\0" each; empty without a group
std::string all()
{
	const auto group = userenv_group();
	std::string variables(256, '\0');
	for (;;) {
		const auto size = userenv::get_vars(group, variables);
		if (size == userenv::FAILED) {
			return {};
		}
		if (size <= variables.size()) {
			variables.resize(size);
			return variables;
		}
		variables.resize(size);	// more than thought: again, in a buffer that fits
	}
}

constexpr char lowercase(const char c)
{
	return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// Whether entry ("key=value") is the variable name, case ignored
bool is_variable(const std::string_view entry, const std::string_view name)
{
	if (entry.size() <= name.size() || entry[name.size()] != '=') {
		return false;
	}
	for (std::size_t i = 0; i < name.size(); ++i) {
		if (lowercase(entry[i]) != lowercase(name[i])) {
			return false;
		}
	}
	return true;
}

} // namespace qos::runtime::environment::detail

namespace qos::runtime::environment {

std::optional<std::string> variable(const std::string_view name)
{
	const auto variables = detail::all();
	const std::string_view all{variables};
	for (std::size_t at = 0; at < all.size();) {
		const auto end = all.find('\0', at);
		const auto entry = all.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
		if (detail::is_variable(entry, name)) {
			return std::string{entry.substr(name.size() + 1)};
		}
		if (end == std::string_view::npos) {
			break;
		}
		at = end + 1;
	}
	return std::nullopt;
}

} // namespace qos::runtime::environment
