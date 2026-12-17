// Config files for modules (see qos/config_file.h)
#include "qos/config_file.h"

#include "qos/modules/debug.h"
#include "qos/modules/fs.h"

#include <charconv>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace qos::config {

std::optional<std::string> load(const std::string_view path)
{
	const auto size = fs::size(path);
	if (size == fs::NO_SIZE) {
		return std::nullopt;
	}
	std::string text(size, '\0');
	if (fs::read(path, 0, std::span<char>{text.data(), text.size()}) != size) {
		std::string line{path};
		line += ": can't be read\n";
		debug::print(line);
		return std::nullopt;
	}
	return text;
}

void print_problems(const std::string_view path, const std::span<const Problem> problems)
{
	for (const auto &problem : problems) {
		char digits[10];
		const auto [end, error] = std::to_chars(digits, digits + sizeof(digits), problem.line);
		std::string line{path};
		line += " line ";
		line.append(digits, end);
		line += ": ";
		line += problem.text;
		line += '\n';
		debug::print(line);	// at once, so others' lines don't come between
	}
}

} // namespace qos::config
