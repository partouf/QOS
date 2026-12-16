#include "places.h"

#include <algorithm>

namespace smb::places::detail {

// "smb://server", as macOS and file managers write it
std::string_view without_scheme(const std::string_view text)
{
	constexpr std::string_view SCHEME = "smb:";
	return text.starts_with(SCHEME) ? text.substr(SCHEME.size()) : text;
}

} // namespace smb::places::detail

namespace smb {

bool is_place(const std::string_view text)
{
	return places::detail::without_scheme(text).starts_with("//") || text.starts_with("\\\\");
}

std::optional<Place> parse_place(const std::string_view text)
{
	if (!is_place(text)) {
		return std::nullopt;
	}
	std::string plain{places::detail::without_scheme(text).substr(2)};
	std::ranges::replace(plain, '\\', '/');
	while (plain.ends_with('/')) {
		plain.pop_back();
	}
	Place place;
	const auto server_end = std::min(plain.find('/'), plain.size());
	place.server = plain.substr(0, server_end);
	if (const auto at = place.server.rfind('@'); at != std::string::npos) {
		place.user = place.server.substr(0, at);
		place.server.erase(0, at + 1);
	}
	if (place.server.empty()) {
		return std::nullopt;
	}
	if (server_end < plain.size()) {
		const auto rest = plain.substr(server_end + 1);
		const auto share_end = std::min(rest.find('/'), rest.size());
		place.share = rest.substr(0, share_end);
		place.path = share_end < rest.size() ? rest.substr(share_end + 1) : std::string{};
		if (place.share.empty()) {
			return std::nullopt;
		}
	}
	return place;
}

std::string_view name_of(const std::string_view path)
{
	const auto slash = path.rfind('/');
	return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

} // namespace smb
