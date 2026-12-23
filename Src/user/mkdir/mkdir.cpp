// mkdir [-p] DIR...: the directories made, the paths from the working
// directory. -p: the missing directories on the way too, and no error for
// one that is there. QOS's own volume has directories only in its root (at
// most 25, names up to 14 characters); FAT (data) any depth. Exits with 0,
// 1 if one wasn't made, 2 for wrong arguments.
#include "../filetools/command.h"
#include "../filetools/refusal.h"

#include "qos/modules/fs.h"
#include "qos/runtime/format.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <string>
#include <string_view>

namespace mkdir::detail {

constexpr std::string_view PROGRAM = "mkdir";
constexpr int DONE = 0;
constexpr int FAILED = 1;
constexpr int WRONG_ARGUMENTS = 2;

int usage()
{
	qos::runtime::print(qos::runtime::stream::err(), "usage: mkdir [-p] DIR...  (-p: with missing parents, no error if there)\n");
	return WRONG_ARGUMENTS;
}

// Whether path is on the root's volume and that is QOS's own format
bool is_on_qos_volume(const std::string_view path)
{
	fs::Root root;
	return filetools::volume_of(path).empty() && fs::root(root) && root.kind != fs::RootKind::FAT_DISK;
}

std::string why_not_made(const std::string_view path)
{
	if (const auto entry = filetools::status_of(path)) {
		return entry->type == fs::Type::DIRECTORY ? "is there already" : "a file is there";
	}
	if (auto reason = filetools::why_directory_unchangeable(path)) {
		return *reason;
	}
	if (is_on_qos_volume(path)) {
		return path.find('/') != std::string_view::npos
			? "QOS's own volume has directories only in its root"
			: "refused by fs (QOS's own volume: at most 25 directories, names up to 14 characters)";
	}
	return "refused by fs (its name, or this place makes no directories)";
}

bool make(const std::string_view given, const std::string_view path)
{
	if (path.empty()) {
		filetools::report(PROGRAM, given, "is the root");
		return false;
	}
	if (fs::make_directory(path)) {
		return true;
	}
	filetools::report(PROGRAM, given, why_not_made(path));
	return false;
}

bool make_with_parents(const std::string_view given, const std::string_view path)
{
	for (std::size_t end = 0; end != std::string_view::npos;) {
		end = path.find('/', end + 1);
		const auto part = path.substr(0, end);
		const auto entry = filetools::status_of(part);
		if (entry && entry->type == fs::Type::DIRECTORY) {
			continue;
		}
		if (entry) {
			filetools::report(PROGRAM, given, fmt::format("{} is a file", filetools::shown(part)));
			return false;
		}
		if (!fs::make_directory(part)) {
			filetools::report(PROGRAM, given, fmt::format("{}: {}", filetools::shown(part), why_not_made(part)));
			return false;
		}
	}
	return true;
}

} // namespace mkdir::detail

int main()
{
	namespace detail = mkdir::detail;
	const auto command = filetools::command("p");
	if (!command || command->operands.empty()) {
		return detail::usage();
	}
	const bool with_parents = command->has('p');
	bool all_made = true;
	for (const std::string_view given : command->operands) {
		const auto path = qos::runtime::paths::fs_path(given);
		if (with_parents && path.empty()) {
			continue;
		}
		all_made = (with_parents ? detail::make_with_parents(given, path) : detail::make(given, path)) && all_made;
	}
	return all_made ? detail::DONE : detail::FAILED;
}
