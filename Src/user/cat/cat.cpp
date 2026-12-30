// cat: copy to the standard output what it reads: without arguments the
// standard input (qos::runtime::stream::in(), channel IN, which the starter leads to
// a file: run_program("bin/cat"sv, {}, {.in = "etc/motd.txt"sv}); without
// that it gives nothing), with arguments those files (taken from the
// working directory, qos/runtime/paths.h), one after another
// ("cat: no such file X" on the standard error for a missing one). An
// executable file (fs::EXECUTABLE: a program) isn't shown, for now: "cat:
// X is a program". Exits with 0, or 1 if a file doesn't exist or is a
// program.
#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace cat::detail {

// Everything from source to out()
void copy(qos::runtime::stream::Stream &source)
{
	char buffer[4096];
	while (const auto count = source.read(std::span<char>{buffer, sizeof(buffer)})) {
		qos::runtime::stream::out().write(std::span<const char>{buffer, count});
	}
}

// Whether path is an executable file (a program)
bool is_program(const std::string_view path)
{
	fs::Entry entry;
	return fs::status(qos::runtime::paths::fs_path(path), entry) && entry.type == fs::Type::REGULAR
		&& (entry.flags & fs::EXECUTABLE) != 0;
}

} // namespace cat::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	if (arguments.empty()) {
		cat::detail::copy(qos::runtime::stream::in());
		return 0;
	}
	bool all_found = true;
	for (const std::string_view path : arguments) {
		if (cat::detail::is_program(path)) {
			qos::runtime::print(qos::runtime::stream::err(), "cat: {} is a program\n", path);
			all_found = false;
			continue;
		}
		qos::runtime::stream::File file{path, qos::runtime::stream::File::Mode::READ};
		if (!file.is_open()) {
			const bool is_refused = qos::runtime::paths::access(qos::runtime::paths::fs_path(path), fs::MAY_READ)
				== fs::AccessResult::REFUSED;
			qos::runtime::print(qos::runtime::stream::err(), "cat: {} {}\n", is_refused ? "not allowed to read" : "no such file", path);
			all_found = false;
			continue;
		}
		cat::detail::copy(file);
		if (file.failed()) {
			qos::runtime::stream::out().flush();
			qos::runtime::print(qos::runtime::stream::err(), "cat: {} can't be read any further\n", path);
			all_found = false;
		}
	}
	return all_found ? 0 : 1;
}
