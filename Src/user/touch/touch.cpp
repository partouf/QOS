// touch FILE...: the files made, empty, where there are none (the paths
// from the working directory). One that is there stays as it is: fs keeps
// no times on QOS's own volume and has no call that sets them on FAT
// (fs::modified only reads them). Exits with 0, 1 if one couldn't be made,
// 2 for wrong arguments.
#include "../filetools/command.h"
#include "../filetools/refusal.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <string_view>

namespace touch::detail {

constexpr std::string_view PROGRAM = "touch";
constexpr int DONE = 0;
constexpr int FAILED = 1;
constexpr int WRONG_ARGUMENTS = 2;

int usage()
{
	qos::runtime::print(qos::runtime::stream::err(), "usage: touch FILE...  (made empty where missing)\n");
	return WRONG_ARGUMENTS;
}

bool touch(const std::string_view given)
{
	const auto path = qos::runtime::paths::fs_path(given);
	if (fs::exists(path) || fs::create(path)) {
		return true;
	}
	filetools::report(PROGRAM, given,
		filetools::why_directory_unchangeable(path).value_or("refused by fs (its name, or no room)"));
	return false;
}

} // namespace touch::detail

int main()
{
	namespace detail = touch::detail;
	const auto command = filetools::command("");
	if (!command || command->operands.empty()) {
		return detail::usage();
	}
	bool all_there = true;
	for (const std::string_view given : command->operands) {
		all_there = detail::touch(given) && all_there;
	}
	return all_there ? detail::DONE : detail::FAILED;
}
