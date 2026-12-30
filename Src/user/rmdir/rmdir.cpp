// rmdir DIR...: the empty directories removed, the paths from the working
// directory. Only FAT (data) removes directories: QOS's own volume keeps
// them. Exits with 0, 1 if one wasn't removed, 2 for wrong arguments.
#include "../filetools/command.h"
#include "../filetools/refusal.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <string_view>

namespace rmdir::detail {

constexpr std::string_view PROGRAM = "rmdir";
constexpr int DONE = 0;
constexpr int FAILED = 1;
constexpr int WRONG_ARGUMENTS = 2;

int usage()
{
	qos::runtime::print(qos::runtime::stream::err(), "usage: rmdir DIR...  (empty directories)\n");
	return WRONG_ARGUMENTS;
}

bool remove(const std::string_view given)
{
	const auto path = qos::runtime::paths::fs_path(given);
	if (path.empty()) {
		filetools::report(PROGRAM, given, "is the root");
		return false;
	}
	const auto entry = filetools::status_of(path);
	if (!entry) {
		filetools::report(PROGRAM, given, filetools::why_not_found(path));
		return false;
	}
	if (entry->type != fs::Type::DIRECTORY) {
		filetools::report(PROGRAM, given, "not a directory");
		return false;
	}
	if (fs::remove(path)) {
		return true;
	}
	filetools::report(PROGRAM, given, filetools::why_directory_not_removed(path));
	return false;
}

} // namespace rmdir::detail

int main()
{
	namespace detail = rmdir::detail;
	const auto command = filetools::command("");
	if (!command || command->operands.empty()) {
		return detail::usage();
	}
	bool all_removed = true;
	for (const std::string_view given : command->operands) {
		all_removed = detail::remove(given) && all_removed;
	}
	return all_removed ? detail::DONE : detail::FAILED;
}
