// mv FROM TO, mv FILE... DIR: files moved (the paths from the working
// directory): to TO, or into DIR under their own names. A file there is
// replaced. Within a volume fs renames it (its data stays): a directory
// too, with what is in it, on FAT (not into itself; over an empty one);
// from one volume to another (QOS's own and data) a file is copied, flags
// kept as cp keeps them, and then removed; a directory isn't.
// Exits with 0, 1 if one wasn't moved, 2 for wrong arguments.
#include "../filetools/canonical.h"
#include "../filetools/command.h"
#include "../filetools/copy.h"
#include "../filetools/refusal.h"

#include "qos/modules/fs.h"
#include "qos/runtime/format.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace mv::detail {

constexpr std::string_view PROGRAM = "mv";
constexpr int DONE = 0;
constexpr int FAILED = 1;
constexpr int WRONG_ARGUMENTS = 2;

int usage()
{
	qos::runtime::print(qos::runtime::stream::err(), "usage: mv FROM TO\n       mv FILE... DIR\n");
	return WRONG_ARGUMENTS;
}

bool is_directory(const std::string_view path)
{
	const auto entry = filetools::status_of(path);
	return entry && entry->type == fs::Type::DIRECTORY;
}

// from copied to to on another volume, then removed; the copy taken away
// again if from can't be (when to wasn't there before)
std::optional<std::string> move_across(const std::string_view from, const std::string_view to)
{
	if (auto reason = filetools::why_refused(from)) {
		return reason;
	}
	const bool was_there = fs::exists(to);
	const auto copied = filetools::copy_file(from, to);
	if (!copied) {
		if (!was_there) {
			static_cast<void>(fs::remove(to));
		}
		return copied.error();
	}
	if (!fs::remove(from)) {
		if (!was_there) {
			static_cast<void>(fs::remove(to));
		}
		return std::string{"copied to the other volume, but fs refused to remove it here: left as it was"};
	}
	if (copied->is_module_dropped) {
		filetools::report(PROGRAM, filetools::shown(from),
			fmt::format("moved, but not marked a module (requires clearance 1, this program has clearance {})",
				qos::runtime::clearance()));
	}
	return std::nullopt;
}

std::optional<std::string> move(const std::string_view from, const std::string_view to)
{
	const auto source = filetools::status_of(from);
	if (!source) {
		return filetools::why_not_found(from);
	}
	const bool is_moved_directory = source->type == fs::Type::DIRECTORY;
	if (is_moved_directory && filetools::volume_of(from) != filetools::volume_of(to)) {
		return std::string{"a directory to another volume (only on the same one: there it is renamed)"};
	}
	if (is_moved_directory && to.starts_with(std::string{from} + "/")) {
		return std::string{"a directory into itself"};
	}
	if (!is_moved_directory && is_directory(to)) {
		return fmt::format("{} is a directory", filetools::shown(to));
	}
	if (from == to) {
		return std::nullopt;
	}
	if (filetools::volume_of(from) != filetools::volume_of(to)) {
		return move_across(from, to);
	}
	if (fs::rename(from, to)) {
		return std::nullopt;
	}
	if (auto reason = filetools::why_refused(from)) {
		return reason;
	}
	return filetools::why_refused(to).value_or("refused by fs (its name?)");
}

} // namespace mv::detail

int main()
{
	namespace detail = mv::detail;
	const auto command = filetools::command("");
	if (!command || command->operands.size() < 2) {
		return detail::usage();
	}
	const auto sources = std::span{command->operands}.first(command->operands.size() - 1);
	auto target = qos::runtime::paths::fs_path(command->operands.back());
	if (const auto leads_to = filetools::canonical(target); detail::is_directory(leads_to)) {
		target = leads_to;	// into the directory a link leads to, not over the link
	}
	const bool is_into_directory = detail::is_directory(target);
	if (sources.size() > 1 && !is_into_directory) {
		filetools::report(detail::PROGRAM, command->operands.back(), "not a directory");
		return detail::FAILED;
	}
	bool all_moved = true;
	for (const std::string_view given : sources) {
		const auto from = qos::runtime::paths::fs_path(given);
		const auto to = is_into_directory ? filetools::path_in(target, from) : target;
		if (const auto problem = detail::move(from, to)) {
			filetools::report(detail::PROGRAM, given, *problem);
			all_moved = false;
		}
	}
	return all_moved ? detail::DONE : detail::FAILED;
}
