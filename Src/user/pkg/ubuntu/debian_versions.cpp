// Debian's versions in order (see debian_versions.h)
#include "debian_versions.h"
#include "../solv.h"

#include <string>

namespace pkg::ubuntu::detail {

// A pool only for comparing versions (no packages in it)
const Pool *comparing_pool()
{
	static Pool *const pool = [] {
		auto *const made = pool_create();
		pool_setdisttype(made, DISTTYPE_DEB);
		return made;
	}();
	return pool;
}

} // namespace pkg::ubuntu::detail

namespace pkg::ubuntu {

std::strong_ordering compare_debian_versions(const std::string_view a, const std::string_view b)
{
	const auto order = pool_evrcmp_str(detail::comparing_pool(), std::string{a}.c_str(), std::string{b}.c_str(), EVRCMP_COMPARE);
	return order <=> 0;
}

} // namespace pkg::ubuntu
