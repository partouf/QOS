// cat: copy to the standard output what it reads: without arguments the
// standard input (qos::user::stream::in(), channel IN, which the starter leads to
// a file: run_program("bin/cat"sv, {}, {.in = "etc/motd.txt"sv}); without
// that it gives nothing), with arguments those files, one after another
// ("cat: no such file X" on the standard error for a missing one). Exits
// with 0, or 1 if a file doesn't exist.
#include "qos/user/print.h"
#include "qos/user/user.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace cat::detail {

// Everything from source to out()
void copy(qos::user::stream::Stream &source)
{
	char buffer[256];
	while (const auto count = source.read(std::span<char>{buffer, sizeof(buffer)})) {
		qos::user::stream::out().write(std::span<const char>{buffer, count});
	}
}

} // namespace cat::detail

int main()
{
	const auto arguments = qos::user::arguments();
	if (arguments.empty()) {
		cat::detail::copy(qos::user::stream::in());
		return 0;
	}
	bool all_found = true;
	for (const std::string_view path : arguments) {
		qos::user::stream::File file{path, qos::user::stream::File::Mode::READ};
		if (!file.is_open()) {
			qos::user::print(qos::user::stream::err(), "cat: no such file {}\n", path);
			all_found = false;
			continue;
		}
		cat::detail::copy(file);
	}
	return all_found ? 0 : 1;
}
