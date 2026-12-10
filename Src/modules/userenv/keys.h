// Case-insensitive keys for the variables' table (ASCII letters)
#pragma once

#include <string_view>

namespace userenv::keys {

// Orders std::string and std::string_view alike (is_transparent), so a key
// is looked up without making a std::string: "Path" and "PATH" are the
// same key
struct Less {
	using is_transparent = void;
	bool operator()(std::string_view left, std::string_view right) const;
};

} // namespace userenv::keys
