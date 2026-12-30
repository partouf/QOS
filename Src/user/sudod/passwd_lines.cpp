#include "passwd_lines.h"

#include "../accounts/password_hash.h"

#include <algorithm>
#include <cstddef>

namespace sudod::passwd_lines::detail {

// Takes the text up to the next end, and end, from rest
std::string_view take(std::string_view &rest, const char end)
{
	const auto size = std::min(rest.find(end), rest.size());
	const auto part = rest.substr(0, size);
	rest.remove_prefix(std::min(size + 1, rest.size()));
	return part;
}

bool is_zero(const std::string_view number)
{
	return number.find_first_not_of('0') == std::string_view::npos;
}

} // namespace sudod::passwd_lines::detail

namespace sudod::passwd_lines {

bool has_login(std::string_view text)
{
	while (!text.empty()) {
		auto line = detail::take(text, '\n');
		detail::take(line, ':');	// the name
		const auto password = detail::take(line, ':');
		const auto uid = detail::take(line, ':');
		const auto gid = detail::take(line, ':');
		if (password.starts_with(accounts::password_hash::START) && !detail::is_zero(uid) && !detail::is_zero(gid)) {
			return true;
		}
	}
	return false;
}

} // namespace sudod::passwd_lines
