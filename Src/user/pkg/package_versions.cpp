// Package versions and product names (see package_versions.h)
// (compare_versions, on libsolv: version_order.cpp)
#include "package_versions.h"

#include <algorithm>

namespace pkg {

bool is_package_version(const std::string_view version)
{
	int parts = 0;
	for (std::size_t at = 0; at <= version.size(); ++parts) {
		const auto end = std::min(version.find('.', at), version.size());
		const auto number = version.substr(at, end - at);
		if (number.empty() || (number.size() > 1 && number.front() == '0')
			|| !std::ranges::all_of(number, [](const char c) { return c >= '0' && c <= '9'; })) {
			return false;
		}
		at = end + 1;
	}
	return parts == 3;
}

std::string ProductNaming::product_of(const std::string_view package) const
{
	return prefix + std::string{package} + suffix;
}

std::optional<std::string> ProductNaming::package_of(const std::string_view product) const
{
	if (product.size() <= prefix.size() + suffix.size() || !product.starts_with(prefix) || !product.ends_with(suffix)) {
		return std::nullopt;
	}
	return std::string{product.substr(prefix.size(), product.size() - prefix.size() - suffix.size())};
}

} // namespace pkg
