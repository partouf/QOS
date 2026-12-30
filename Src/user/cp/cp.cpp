// cp [-r] FROM TO, cp [-r] FROM... DIR: files copied (the paths from the
// working directory): to TO, or into DIR under their own names. A file there
// is overwritten. The copy keeps the executable flag (a program stays one it
// can run; MODULE where this program's clearance may set it) and on ext4 the
// mode. Files of any size (copied in pieces); with -r (or -R) directories
// too, with everything in them, into one that is there already as well. A
// link is copied as what it leads to, with -r as a link. Exits with 0, 1 if
// something wasn't copied, 2 for wrong arguments.
#include "tree.h"
#include "../filetools/canonical.h"
#include "../filetools/command.h"
#include "../filetools/copy.h"
#include "../filetools/refusal.h"

#include "qos/modules/fs.h"
#include "qos/runtime/format.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <span>
#include <string>
#include <string_view>

namespace cp::detail {

constexpr std::string_view PROGRAM = "cp";
constexpr int DONE = 0;
constexpr int FAILED = 1;
constexpr int WRONG_ARGUMENTS = 2;

int usage()
{
	qos::runtime::print(qos::runtime::stream::err(), "usage: cp [-r] FROM TO\n       cp [-r] FROM... DIR  (-r or -R: directories with what's in them)\n");
	return WRONG_ARGUMENTS;
}

bool is_directory(const std::string_view path)
{
	const auto entry = filetools::status_of(path);
	return entry && entry->type == fs::Type::DIRECTORY;
}

bool copy(const std::string_view given, const std::string_view from, const std::string_view to)
{
	const auto copied = filetools::copy_file(from, to);
	if (!copied) {
		filetools::report(PROGRAM, given, copied.error());
		return false;
	}
	if (copied->is_module_dropped) {
		filetools::report(PROGRAM, given,
			fmt::format("copied, but not marked a module (requires clearance 1, this program has clearance {})",
				qos::runtime::clearance()));
	}
	return true;
}

bool copy_any(const std::string_view given, const std::string_view to, const bool is_recursive)
{
	const auto path = qos::runtime::paths::fs_path(given);
	const auto entry = filetools::status_of(path);
	if (is_recursive && entry && entry->type == fs::Type::LINK) {
		return tree::copy_link(path, to);
	}
	const auto from = filetools::canonical(path);
	if (!is_directory(from) && !from.empty()) {
		return copy(given, from, to);
	}
	if (!is_recursive) {
		filetools::report(PROGRAM, given, "is a directory: cp -r copies it with what's in it");
		return false;
	}
	if (from.empty() || to == from || to.starts_with(from + "/")) {
		filetools::report(PROGRAM, given, from.empty() ? "the root isn't copied" : "a directory into itself");
		return false;
	}
	return tree::copy_directory(from, to, [](const std::string_view file, const std::string_view copied_to) {
		return copy(filetools::shown(file), file, copied_to);
	});
}

} // namespace cp::detail

int main()
{
	namespace detail = cp::detail;
	const auto command = filetools::command("rR");
	if (!command || command->operands.size() < 2) {
		return detail::usage();
	}
	const auto sources = std::span{command->operands}.first(command->operands.size() - 1);
	const auto target = filetools::canonical(qos::runtime::paths::fs_path(command->operands.back()));
	const bool is_recursive = command->has('r') || command->has('R');
	const bool is_into_directory = detail::is_directory(target);
	if (sources.size() > 1 && !is_into_directory) {
		filetools::report(detail::PROGRAM, command->operands.back(), "not a directory");
		return detail::FAILED;
	}
	bool all_copied = true;
	for (const std::string_view given : sources) {
		const auto to = is_into_directory ? filetools::path_in(target, qos::runtime::paths::fs_path(given)) : target;
		all_copied = detail::copy_any(given, to, is_recursive) && all_copied;
	}
	return all_copied ? detail::DONE : detail::FAILED;
}
