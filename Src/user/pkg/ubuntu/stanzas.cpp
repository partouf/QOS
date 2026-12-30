// Debian's control format (see stanzas.h)
#include "stanzas.h"

#include <algorithm>

namespace pkg::ubuntu::detail {

// The end of the field that begins at `at`: behind its last line's '\n'
std::size_t field_end(const std::string_view stanza, std::size_t at)
{
	do {
		const auto newline = stanza.find('\n', at);
		at = newline == std::string_view::npos ? stanza.size() : newline + 1;
	} while (at < stanza.size() && (stanza[at] == ' ' || stanza[at] == '\t'));
	return at;
}

bool is_field_at(const std::string_view stanza, const std::size_t at, const std::string_view name)
{
	return stanza.size() > at + name.size() && stanza[at + name.size()] == ':' && stanza.substr(at, name.size()) == name;
}

} // namespace pkg::ubuntu::detail

namespace pkg::ubuntu {

std::string_view next_stanza(const std::string_view text, std::size_t &at)
{
	while (at < text.size() && text[at] == '\n') {
		++at;
	}
	const auto start = at;
	const auto end = std::min(text.find("\n\n", at), text.size());
	at = end;
	return text.substr(start, end - start);
}

std::string_view field(const std::string_view stanza, const std::string_view name)
{
	for (std::size_t at = 0; at < stanza.size();) {
		const auto end = detail::field_end(stanza, at);
		if (detail::is_field_at(stanza, at, name)) {
			auto value = stanza.substr(at + name.size() + 1, end - at - name.size() - 1);
			while (value.starts_with(' ')) {
				value.remove_prefix(1);
			}
			while (value.ends_with('\n') || value.ends_with(' ')) {
				value.remove_suffix(1);
			}
			return value;
		}
		at = end;
	}
	return {};
}

std::string without_field(const std::string_view stanza, const std::string_view name)
{
	std::string kept;
	for (std::size_t at = 0; at < stanza.size();) {
		const auto end = detail::field_end(stanza, at);
		if (!detail::is_field_at(stanza, at, name)) {
			kept += stanza.substr(at, end - at);
		}
		at = end;
	}
	return kept;
}

} // namespace pkg::ubuntu
