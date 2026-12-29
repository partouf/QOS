#include "output.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <algorithm>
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
	if (length == fs::FAILED) {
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
// clearance or a higher number; never a core file)
bool is_writable(const listing::Item &item)
{
	return item.entry.clearance >= qos::runtime::clearance() && (item.entry.flags & fs::CORE) == 0;
}

// "rwxr-xr-x" of a mode; s and t (S and T without the x) as POSIX ls
std::string mode_text(const std::uint32_t mode)
{
	std::string text = "rwxrwxrwx";
	for (std::size_t i = 0; i < text.size(); ++i) {
		if ((mode & (0400u >> i)) == 0) {
			text[i] = '-';
		}
	}
	const auto mark = [&text, mode](const std::uint32_t bit, const std::size_t place, const char with_x, const char without_x) {
		if ((mode & bit) != 0) {
			text[place] = text[place] == 'x' ? with_x : without_x;
		}
	};
	mark(04000, 2, 's', 'S');
	mark(02000, 5, 's', 'S');
	mark(01000, 8, 't', 'T');
	return text;
}

// How wide the items' uids and gids are; 0: none has them. int: the only
// type {fmt} takes for a width here (qos/runtime/format.h)
struct Widths {
	int user = 0;
	int group = 0;
};

Widths widths_of(const std::span<const listing::Item> items)
{
	Widths widths;
	for (const auto &item : items) {
		if (item.ownership) {
			widths.user = std::max(widths.user, static_cast<int>(std::to_string(item.ownership->user).size()));
			widths.group = std::max(widths.group, static_cast<int>(std::to_string(item.ownership->group).size()));
		}
	}
	return widths;
}

// "drwxr-xr-x 1000 1000" on ext4; "drwx 9" elsewhere: what this program may
// do and QOS's clearance, as wide as the others when they are listed together
std::string access_text(const listing::Item &item, const Widths &widths)
{
	if (item.ownership) {
		return fmt::format("{}{} {:>{}} {:>{}}", type_of(item), mode_text(item.ownership->mode), item.ownership->user, widths.user,
			item.ownership->group, widths.group);
	}
	const bool is_executable = is_program(item) || listing::is_directory(item);
	const char clearance = item.entry.clearance <= 9 ? static_cast<char>('0' + item.entry.clearance) : '?';
	const auto text = fmt::format("{}r{}{} {}", type_of(item), is_writable(item) ? 'w' : '-', is_executable ? 'x' : '-', clearance);
	constexpr int MODE_AND_SPACES = 12;
	return widths.user == 0 ? text : fmt::format("{:<{}}", text, MODE_AND_SPACES + widths.user + widths.group);
}

void print_long(const listing::Item &item, const Widths &widths, const options::Options &options)
{
	qos::runtime::println("{} {:>7} {} {}{}{}", access_text(item, widths), size_text(item, options), time_text(item), item.name,
		mark_of(item, options.mark), target_of(item));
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
	const auto widths = detail::widths_of(items);
	for (const auto &item : items) {
		if (options.is_long) {
			detail::print_long(item, widths, options);
		} else {
			qos::runtime::println("{}{}", item.name, detail::mark_of(item, options.mark));
		}
	}
}

} // namespace ls::output
