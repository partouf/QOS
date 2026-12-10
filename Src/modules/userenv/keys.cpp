#include "keys.h"

#include <algorithm>

namespace userenv::keys::detail {

constexpr char lowercase(const char c)
{
	return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

} // namespace userenv::keys::detail

namespace userenv::keys {

bool Less::operator()(const std::string_view left, const std::string_view right) const
{
	return std::ranges::lexicographical_compare(left, right, {}, detail::lowercase, detail::lowercase);
}

} // namespace userenv::keys
