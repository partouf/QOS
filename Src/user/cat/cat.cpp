// cat: copy to the standard output what it reads: without arguments the
// standard input (qos::stream::in(), channel IN, which the starter leads to
// a file: run_program("bin/cat"sv, {}, {.in = "etc/motd.txt"sv}); without
// that it gives nothing), with arguments those files, one after another
// ("cat: no such file X" on the standard error for a missing one). Exits
// with the number of bytes copied.
#include "qos/stream.h"
#include "qos/user.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace cat::detail {

// Everything from source to out(); the number of bytes
std::uint32_t copy(qos::stream::Stream &source)
{
	char buffer[256];
	std::uint32_t total = 0;
	while (const auto count = source.read(std::span<char>{buffer, sizeof(buffer)})) {
		qos::stream::out().write(std::span<const char>{buffer, count});
		total += count;
	}
	return total;
}

} // namespace cat::detail

int main()
{
	const auto arguments = qos::user::arguments();
	if (arguments.empty()) {
		return static_cast<int>(cat::detail::copy(qos::stream::in()));
	}
	std::uint32_t total = 0;
	for (const std::string_view path : arguments) {
		qos::stream::File file{path, qos::stream::File::Mode::READ};
		if (!file.is_open()) {
			qos::print(qos::stream::err(), "cat: no such file {}\n", path);
			continue;
		}
		total += cat::detail::copy(file);
	}
	return static_cast<int>(total);
}
