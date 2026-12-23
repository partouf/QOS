// Package versions in order, as libsolv orders them (see package_versions.h)
#include "package_versions.h"
#include "solv.h"

namespace pkg::detail {

// A pool only for comparing versions (no packages in it)
const Pool *comparing_pool()
{
	static Pool *const pool = pool_create();
	return pool;
}

} // namespace pkg::detail

namespace pkg {

std::strong_ordering compare_versions(const std::string_view a, const std::string_view b)
{
	const auto order = pool_evrcmp_str(detail::comparing_pool(), std::string{a}.c_str(), std::string{b}.c_str(), EVRCMP_COMPARE);
	return order <=> 0;
}

} // namespace pkg
