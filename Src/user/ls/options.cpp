#include "options.h"

#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

namespace ls::options::detail {

// The option letter set in options; false if ls doesn't know it
bool apply(const char letter, Options &options)
{
	switch (letter) {
	case 'l': options.is_long = true; return true;
	case 'a': options.shows_dots = options.shows_hidden = true; return true;
	case 'A': options.shows_hidden = true; return true;
	case 'd': options.lists_directories = true; return true;
	case 'R': options.is_recursive = true; return true;
	case 'h': options.is_human_readable = true; return true;
	case 'r': options.is_reversed = true; return true;
	case 'S': options.order = Order::SIZE; return true;
	case 't': options.order = Order::TIME; return true;
	case 'U': options.order = Order::DIRECTORY; return true;
	case 'F': options.mark = Mark::CLASSIFY; return true;
	case 'p': options.mark = Mark::DIRECTORIES; return true;
	case '1': return true;	// one name a line: always so
	default: return false;
	}
}

} // namespace ls::options::detail

namespace ls::options {

bool Options::needs_times() const
{
	return is_long || order == Order::TIME;
}

std::optional<Options> parse(const qos::runtime::Arguments arguments, std::vector<std::string_view> &names)
{
	Options options;
	bool has_ended = false;	// after "--" everything is a name
	for (const std::string_view argument : arguments) {
		if (has_ended || argument.size() < 2 || argument.front() != '-') {
			names.push_back(argument);
		} else if (argument == "--") {
			has_ended = true;
		} else {
			for (const char letter : argument.substr(1)) {
				if (!detail::apply(letter, options)) {
					qos::runtime::println(qos::runtime::stream::err(), "ls: unknown option: -{}", letter);
					return std::nullopt;
				}
			}
		}
	}
	return options;
}

} // namespace ls::options
