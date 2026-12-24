// ls's options (ls -lah ...)
#pragma once

#include "qos/runtime/program.h"

#include <optional>
#include <string_view>
#include <vector>

namespace ls::options {

enum class Order {
	NAME,		// by name, byte by byte (the default)
	SIZE,		// -S: largest first, then by name
	TIME,		// -t: last written first, then by name (no time: last)
	DIRECTORY,	// -U: as the directory holds them
};

enum class Mark {
	NONE,
	DIRECTORIES,	// -p: '/' after a directory
	CLASSIFY,	// -F: '/' a directory, '*' a program, '@' a link
};

struct Options {
	bool is_long = false;		// -l
	bool shows_dots = false;	// -a: also names starting with '.', and . and ..
	bool shows_hidden = false;	// -A (or -a): names starting with '.'
	bool lists_directories = false;	// -d: a directory itself, not what is in it
	bool is_recursive = false;	// -R
	bool is_human_readable = false;	// -h: sizes in K, M, G
	bool is_reversed = false;	// -r
	Order order = Order::NAME;
	Mark mark = Mark::NONE;

	// Whether the items need their times (-l shows them, -t sorts by them)
	bool needs_times() const;
};

// The options among arguments, the other arguments (the names) into names;
// "--" ends the options. nullopt, with "ls: unknown option: -x" on the
// standard error, for an option ls doesn't know.
std::optional<Options> parse(qos::runtime::Arguments arguments, std::vector<std::string_view> &names);

} // namespace ls::options
