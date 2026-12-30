// chmod MODE FILE...: who may read, write and run each file (the paths from
// the working directory). MODE is octal ("755", "0644") or symbolic, comma-
// separated clauses as "+x", "a-x", "u+x,go-w", "=rx" (X: x only if the file
// is executable already, or a directory). On ext4 the whole mode is kept.
// Elsewhere QOS keeps one permission per file, the executable flag
// (fs::EXECUTABLE): only MODE's x bits count there, for whomever they are, and a
// directory is accepted as it is; the module flag stays.
// Exits with 0, 1 if one wasn't changed, 2 for wrong arguments.
#include "../filetools/refusal.h"
#include "mode.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace chmod::detail {

constexpr std::string_view PROGRAM = "chmod";
constexpr int DONE = 0;
constexpr int FAILED = 1;
constexpr int WRONG_ARGUMENTS = 2;

int usage()
{
	qos::runtime::print(qos::runtime::stream::err(),
		"usage: chmod MODE FILE...\n"
		"  MODE: [ugoa]*(+|-|=)[rwxXst]*[,...] or octal (755)\n"
		"  (ext4 keeps all of it; elsewhere only x counts: may it be run)\n");
	return WRONG_ARGUMENTS;
}

std::string why_not_changed(const std::string_view path, const fs::Entry &entry)
{
	if (auto reason = filetools::why_unchangeable(path)) {
		return *reason;
	}
	if ((entry.flags & fs::MODULE) != 0 && qos::runtime::clearance() > programs::CLEARANCE_MODULES) {
		return "a module: changing its flags requires clearance 1";
	}
	return "refused by fs (this place keeps no flags)";
}

bool change(const std::string_view given, const mode::Mode &mode)
{
	const auto path = qos::runtime::paths::fs_path(given);
	const auto entry = filetools::status_of(path);
	if (!entry) {
		filetools::report(PROGRAM, given, filetools::is_out_of_reach(path) ? "not allowed" : "no such file or directory");
		return false;
	}
	const bool is_directory = entry->type == fs::Type::DIRECTORY;
	if (fs::Ownership ownership; fs::ownership(path, ownership)) {
		const auto wanted = mode::applied(mode, ownership.mode, is_directory, false);
		const auto result = fs::set_ownership(path, {wanted, fs::AS_IT_IS, fs::AS_IT_IS});
		if (result == fs::OwnershipResult::DONE) {
			return true;
		}
		filetools::report(PROGRAM, given, result == fs::OwnershipResult::NOT_THE_CALLERS
			? "only its owner may (or sudo)" : "refused by fs (a read-only volume, or the disk)");
		return false;
	}
	if (is_directory) {
		return true;
	}
	constexpr std::uint32_t EXECUTE_BITS = 0111;
	const auto wanted = mode::applied(mode, (entry->flags & fs::EXECUTABLE) != 0 ? EXECUTE_BITS : 0, false, true);
	const std::uint32_t flags = (entry->flags & fs::MODULE) | ((wanted & EXECUTE_BITS) != 0 ? fs::EXECUTABLE : 0);
	if (fs::set_flags(path, flags)) {
		return true;
	}
	filetools::report(PROGRAM, given, why_not_changed(path, *entry));
	return false;
}

} // namespace chmod::detail

int main()
{
	namespace detail = chmod::detail;
	auto arguments = qos::runtime::arguments();
	auto first = arguments.begin();
	if (first != arguments.end() && *first == "--") {
		++first;
	}
	if (arguments.end() - first < 2) {
		return detail::usage();
	}
	const auto mode = chmod::mode::parse(*first);
	if (!mode) {
		return detail::usage();
	}
	bool all_changed = true;
	for (auto file = first + 1; file != arguments.end(); ++file) {
		all_changed = detail::change(*file, *mode) && all_changed;
	}
	return all_changed ? detail::DONE : detail::FAILED;
}
