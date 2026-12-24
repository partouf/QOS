#include "output.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <charconv>
#include <ctime>

namespace ls::output::detail {

bool is_program(const listing::Item &item)
{
	return item.entry.type == fs::Type::REGULAR && (item.entry.flags & fs::EXECUTABLE) != 0;
}

char type_of(const listing::Item &item)
{
	switch (item.entry.type) {
	case fs::Type::DIRECTORY: return 'd';
	case fs::Type::LINK: return 'l';
	case fs::Type::DEVICE: return 'c';
	case fs::Type::STREAM: return 'p';
	default: return '-';
	}
}

// What -F or -p puts after the name
std::string_view mark_of(const listing::Item &item, const options::Mark mark)
{
	if (mark == options::Mark::NONE) {
		return {};
	}
	if (listing::is_directory(item)) {
		return "/";
	}
	if (mark == options::Mark::CLASSIFY) {
		if (item.entry.type == fs::Type::LINK) {
			return "@";
		}
		if (is_program(item)) {
			return "*";
		}
	}
	return {};
}

std::string size_text(const listing::Item &item, const options::Options &options)
{
	if (listing::is_directory(item)) {
		return "-";
	}
	return options.is_human_readable ? human_size(item.entry.size) : std::to_string(item.entry.size);
}

// " -> target" for a link, empty for anything else
std::string target_of(const listing::Item &item)
{
	if (item.entry.type != fs::Type::LINK) {
		return {};
	}
	std::string target(item.entry.size, '\0');
	const auto length = fs::target(item.path, target);
	if (length == fs::NO_SIZE) {
		return {};
	}
	target.resize(length < target.size() ? length : target.size());
	return " -> " + target;
}

// "2026-12-23 21:05" (UTC), or "-" padded to that width without a time
std::string time_text(const listing::Item &item)
{
	constexpr std::size_t WIDTH = 16;
	if (item.modified == 0) {
		return std::string(WIDTH - 1, ' ') + "-";
	}
	const std::time_t seconds = item.modified;
	std::tm parts{};
	char text[WIDTH + 1];
	if (gmtime_r(&seconds, &parts) == nullptr || std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &parts) != WIDTH) {
		return std::string(WIDTH - 1, ' ') + "?";
	}
	return text;
}

// Whether this program may change it (fs.h: a file or directory of its
// group or a higher number; never a core file)
bool is_writable(const listing::Item &item)
{
	return item.entry.group >= qos::runtime::group() && (item.entry.flags & fs::CORE) == 0;
}

void print_long(const listing::Item &item, const options::Options &options)
{
	const bool is_executable = is_program(item) || listing::is_directory(item);
	const char group = item.entry.group <= 9 ? static_cast<char>('0' + item.entry.group) : '?';
	qos::runtime::println("{}r{}{} {} {:>7} {} {}{}{}", type_of(item), is_writable(item) ? 'w' : '-', is_executable ? 'x' : '-',
		group, size_text(item, options), time_text(item), item.name, mark_of(item, options.mark), target_of(item));
}

} // namespace ls::output::detail

namespace ls::output {

std::string human_size(const std::uint64_t size)
{
	constexpr std::uint64_t UNIT = 1024;
	constexpr char SUFFIXES[] = {'K', 'M', 'G', 'T'};
	if (size < UNIT) {
		return std::to_string(size);
	}
	std::size_t suffix = 0;
	std::uint64_t divisor = UNIT;
	while (suffix + 1 < sizeof(SUFFIXES) && size >= divisor * UNIT) {
		divisor *= UNIT;
		++suffix;
	}
	std::string text;
	// in tenths, rounded up: one decimal below 10, else whole units rounded up
	const std::uint64_t tenths = (size * 10 + divisor - 1) / divisor;
	if (tenths < 100) {
		text = std::to_string(tenths / 10) + '.' + static_cast<char>('0' + tenths % 10);
	} else {
		text = std::to_string((size + divisor - 1) / divisor);
	}
	return text + SUFFIXES[suffix];
}

void print(const std::span<const listing::Item> items, const options::Options &options)
{
	for (const auto &item : items) {
		if (options.is_long) {
			detail::print_long(item, options);
		} else {
			qos::runtime::println("{}{}", item.name, detail::mark_of(item, options.mark));
		}
	}
}

} // namespace ls::output
