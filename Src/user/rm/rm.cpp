// rm [-f] [-r|-R] PATH...: the files removed, the paths from the working
// directory. -f: no error for one that isn't there. -r (or -R): a directory
// too, with everything in it, depth first; not the root, not a mount point
// itself (what is in one is fine). Without -r a directory stays. What can't
// be removed is reported and the rest goes on; QOS's own volume keeps its
// directories (fs removes only their files). Exits with 0, 1 if anything
// wasn't removed, 2 for wrong arguments.
#include "../filetools/command.h"
#include "../filetools/refusal.h"

#include "qos/modules/fs.h"
#include "qos/runtime/format.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rm::detail {

constexpr std::string_view PROGRAM = "rm";
constexpr int DONE = 0;
constexpr int FAILED = 1;
constexpr int WRONG_ARGUMENTS = 2;

int usage()
{
	qos::runtime::print(qos::runtime::stream::err(),
		"usage: rm [-f] [-r] PATH...  (-f: no error for a missing one; -r or -R: directories with what's in them)\n");
	return WRONG_ARGUMENTS;
}

bool remove_file(const std::string_view shown_as, const std::string_view path)
{
	if (fs::remove(path)) {
		return true;
	}
	filetools::report(PROGRAM, shown_as, filetools::why_refused(path).value_or("refused by fs"));
	return false;
}

// The names in directory, all read before anything in it is removed
std::vector<std::string> names_in(const std::string_view directory)
{
	std::vector<std::string> names;
	fs::Entry entry;
	std::string name;
	for (std::uint32_t index = 0; fs::entry(directory, index, entry, name); ++index) {
		names.push_back(name);
	}
	return names;
}

bool remove_tree(std::string_view shown_as, std::string_view path);

bool remove_directory(const std::string_view shown_as, const std::string_view path)
{
	if (path.empty()) {
		filetools::report(PROGRAM, shown_as, "the root stays");
		return false;
	}
	if (filetools::volume_of(path) == path) {
		filetools::report(PROGRAM, shown_as, "a mount point stays (what is in it can go: rm -r /POINT/NAME)");
		return false;
	}
	bool all_removed = true;
	for (const auto &name : names_in(path)) {
		const auto inner = fmt::format("{}/{}", path, name);
		all_removed = remove_tree(filetools::shown(inner), inner) && all_removed;
	}
	if (fs::remove(path)) {
		return all_removed;
	}
	filetools::report(PROGRAM, shown_as, filetools::why_directory_not_removed(path));
	return false;
}

// What is at path, a directory with everything in it
bool remove_tree(const std::string_view shown_as, const std::string_view path)
{
	fs::Entry entry;
	if (!fs::status(path, entry)) {
		filetools::report(PROGRAM, shown_as, "gone meanwhile");
		return false;
	}
	if (entry.type == fs::Type::LINK) {
		if (fs::remove(path)) {
			return true;
		}
		filetools::report(PROGRAM, shown_as, "this link can't be removed (one of etc/links.conf: ln -d)");
		return false;
	}
	return entry.type == fs::Type::DIRECTORY ? remove_directory(shown_as, path) : remove_file(shown_as, path);
}

bool remove(const std::string_view given, const bool is_forced, const bool is_recursive)
{
	const auto path = qos::runtime::paths::fs_path(given);
	fs::Entry entry;
	if (!fs::status(path, entry)) {
		if (is_forced && !filetools::is_out_of_reach(path)) {
			return true;
		}
		filetools::report(PROGRAM, given, filetools::why_not_found(path));
		return false;
	}
	if (entry.type != fs::Type::DIRECTORY) {
		return remove_file(given, path);
	}
	if (!is_recursive) {
		filetools::report(PROGRAM, given, "is a directory: rm -r removes it with what's in it");
		return false;
	}
	return remove_directory(given, path);
}

} // namespace rm::detail

int main()
{
	namespace detail = rm::detail;
	const auto command = filetools::command("frR");
	if (!command || (command->operands.empty() && !command->has('f'))) {
		return detail::usage();
	}
	const bool is_recursive = command->has('r') || command->has('R');
	bool all_removed = true;
	for (const std::string_view given : command->operands) {
		all_removed = detail::remove(given, command->has('f'), is_recursive) && all_removed;
	}
	return all_removed ? detail::DONE : detail::FAILED;
}
