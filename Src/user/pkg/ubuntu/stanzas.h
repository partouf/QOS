#pragma once

// Debian's control format (Packages, dpkg's status, a .deb's control
// file): stanzas with an empty line between them, "Field: value" lines,
// lines that begin with a blank belonging to the field before. Views into
// the text given. Pure.

#include <string>
#include <string_view>

namespace pkg::ubuntu {

// The stanza at `at`, which moves on to the next; empty at the text's end
std::string_view next_stanza(std::string_view text, std::size_t &at);

// The field's value, further lines included (as "\n ..."); empty if there is none
std::string_view field(std::string_view stanza, std::string_view name);

// The stanza without the field
std::string without_field(std::string_view stanza, std::string_view name);

} // namespace pkg::ubuntu
