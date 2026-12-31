#pragma once
// Keys from the bytes a terminal in raw mode sends (an xterm's sequences,
// Docs/Ncurses.md, "The key sequences"). Plain C++: tools/tests builds it
// for the host.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ftasklist::keys {

enum class Kind : std::uint8_t { CHARACTER, ESCAPE, UP, DOWN, PAGE_UP, PAGE_DOWN, HOME, END, F9 };

struct Key {
	Kind kind;
	char character = 0;	// CHARACTER's
	bool operator==(const Key &) const = default;
};

class Reader {
public:
	void add(std::string_view bytes) { bytes_ += bytes; }

	// The next key; nullopt if there is none, or its sequence isn't whole
	// yet. Keys not in Kind are skipped.
	std::optional<Key> next();

	// Nothing more came for a while: an Esc alone was the key, a sequence
	// broken off is dropped
	std::optional<Key> give_up_waiting();

private:
	std::string bytes_;
};

} // namespace ftasklist::keys
