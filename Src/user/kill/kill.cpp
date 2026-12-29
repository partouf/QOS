// kill NUMBER...: ends the programs with these numbers (bin/tasklist's NUM),
// each with every program started from it, as if killed (QKernel's END: they
// end with exit code 137). A program may end the programs it started,
// directly or not; `sudo kill NUMBER...` ends others too, which sbin/sudod
// does itself (as a daemon), only those of the clearance its key grants or a less
// privileged one. Exits with 0 when each is ending, 1 if one isn't (no
// such program, or not the caller's to end), 2 for arguments.
#include "qos/abi/run.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>

namespace kill::detail {

std::optional<std::uint32_t> number_of(const std::string_view text)
{
	std::uint32_t number = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
	if (text.empty() || error != std::errc{} || end != text.data() + text.size() || number == 0) {
		return std::nullopt;
	}
	return number;
}

} // namespace kill::detail

int main()
{
	auto &err = qos::runtime::stream::err();
	const auto arguments = qos::runtime::arguments();
	if (arguments.empty()) {
		qos::runtime::println(err, "usage: kill NUMBER...   (the programs' numbers, as tasklist shows them)");
		return 2;
	}
	for (const std::string_view argument : arguments) {
		if (!kill::detail::number_of(argument)) {
			qos::runtime::println(err, "kill: {}: not a program's number", argument);
			return 2;
		}
	}
	int status = 0;
	for (const std::string_view argument : arguments) {
		const auto number = *kill::detail::number_of(argument);
		switch (qos::runtime::end(number)) {
		case qos::run::EndResult::ENDING: qos::runtime::println("kill: {}: ending", number); break;
		case qos::run::EndResult::NO_PROGRAM:
			qos::runtime::println(err, "kill: {}: no such program", number);
			status = 1;
			break;
		case qos::run::EndResult::NOT_ALLOWED:
			qos::runtime::println(err, "kill: {}: not started from this session's programs: sudo kill {}", number, number);
			status = 1;
			break;
		}
	}
	return status;
}
