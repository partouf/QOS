#pragma once
// etc/homes.conf: the directory new users' homes are made in, as a path on a
// line of its own ('#': a comment)
#include <string>
#include <string_view>

namespace userenv::home_places {

constexpr std::string_view DEFAULT = "/data/home";

// From the root, without a '/' at its end, and as etc/passwd can hold it
bool is_place(std::string_view path);

// The place in the file's text; DEFAULT if it has none that is one
std::string place_in(std::string_view text);

std::string text_for(std::string_view place);

} // namespace userenv::home_places
