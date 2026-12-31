#include "keys.h"

#include <charconv>
#include <cstddef>

namespace ftasklist::keys::detail {

constexpr char ESCAPE = 0x1B;

// ESC O x and ESC [ x (with modifiers before the x: the same key)
std::optional<Kind> kind_of_letter(const char final)
{
	switch (final) {
	case 'A': return Kind::UP;
	case 'B': return Kind::DOWN;
	case 'H': return Kind::HOME;
	case 'F': return Kind::END;
	default: return std::nullopt;
	}
}

// ESC [ n ~
std::optional<Kind> kind_of_number(const std::string_view parameters)
{
	std::uint32_t number = 0;
	std::from_chars(parameters.data(), parameters.data() + parameters.size(), number);
	switch (number) {
	case 1:
	case 7: return Kind::HOME;
	case 4:
	case 8: return Kind::END;
	case 5: return Kind::PAGE_UP;
	case 6: return Kind::PAGE_DOWN;
	case 20: return Kind::F9;
	default: return std::nullopt;
	}
}

} // namespace ftasklist::keys::detail

namespace ftasklist::keys {

std::optional<Key> Reader::next()
{
	while (!bytes_.empty()) {
		if (bytes_[0] != detail::ESCAPE) {
			const Key key{Kind::CHARACTER, bytes_[0]};
			bytes_.erase(0, 1);
			return key;
		}
		if (bytes_.size() == 1) {
			return std::nullopt;
		}
		if (bytes_[1] == detail::ESCAPE) {
			bytes_.erase(0, 1);
			return Key{Kind::ESCAPE};
		}
		if (bytes_[1] != '[' && bytes_[1] != 'O') {
			bytes_.erase(0, 2);	// Alt with a key
			continue;
		}
		std::size_t end = 2;
		while (end < bytes_.size() && (bytes_[end] < '@' || bytes_[end] > '~')) {
			++end;
		}
		if (end == bytes_.size()) {
			return std::nullopt;
		}
		const auto kind = bytes_[end] == '~' ? detail::kind_of_number(std::string_view{bytes_}.substr(2, end - 2))
			: detail::kind_of_letter(bytes_[end]);
		bytes_.erase(0, end + 1);
		if (kind) {
			return Key{*kind};
		}
	}
	return std::nullopt;
}

std::optional<Key> Reader::give_up_waiting()
{
	const bool is_escape = bytes_.size() == 1 && bytes_[0] == detail::ESCAPE;
	bytes_.clear();
	return is_escape ? std::optional{Key{Kind::ESCAPE}} : std::nullopt;
}

} // namespace ftasklist::keys
