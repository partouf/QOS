#pragma once
// What a command names on a server: [smb:]//[USER@]SERVER[:PORT][/SHARE[/PATH]]

#include <optional>
#include <string>
#include <string_view>

namespace smb {

struct Place {
	std::string user;	// "" if not given
	std::string server;	// with ":PORT" if given, as libsmb2 takes it
	std::string share;
	std::string path;	// in the share, without a '/' in front; "": its root
};

// nullopt if text isn't of that form. '\' does as well as '/'.
std::optional<Place> parse_place(std::string_view text);
bool is_place(std::string_view text);

// The last part of a path
std::string_view name_of(std::string_view path);

} // namespace smb
