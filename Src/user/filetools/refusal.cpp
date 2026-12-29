#include "refusal.h"

#include "qos/runtime/format.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <cstdint>

namespace filetools::detail {

std::string clearance_refusal(const std::string_view path, const std::uint32_t clearance)
{
	return fmt::format("{} requires clearance {}, this program has clearance {}", shown(path), clearance, qos::runtime::clearance());
}

} // namespace filetools::detail

namespace filetools {

std::string_view directory_of(const std::string_view path)
{
	const auto slash = path.rfind('/');
	return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

std::string path_in(const std::string_view directory, const std::string_view path)
{
	const auto name = path.substr(path.rfind('/') + 1);
	return directory.empty() ? std::string{name} : fmt::format("{}/{}", directory, name);
}

std::string volume_of(const std::string_view path)
{
	const auto first = path.substr(0, path.find('/'));
	fs::Entry entry;
	std::string name;
	for (std::uint32_t index = 0; fs::mount_point(index, entry, name); ++index) {
		if (name == first) {
			return name;
		}
	}
	return {};
}

std::optional<fs::Entry> status_of(const std::string_view path)
{
	fs::Entry entry;
	if (!fs::status(path, entry)) {
		return std::nullopt;
	}
	return entry;
}

std::optional<std::string> why_unchangeable(const std::string_view path)
{
	const auto entry = status_of(path);
	if (!entry) {
		return std::nullopt;
	}
	if ((entry->flags & fs::CORE) != 0) {
		return std::string{"a core file of the boot, which fs never changes"};
	}
	if (entry->clearance < qos::runtime::clearance()) {
		return detail::clearance_refusal(path, entry->clearance);
	}
	return std::nullopt;
}

std::optional<std::string> why_directory_unchangeable(const std::string_view path)
{
	const auto directory = directory_of(path);
	if (!volume_of(directory).empty() && directory.find('/') == std::string_view::npos) {
		return std::nullopt;	// a mount point: its layer decides
	}
	const auto entry = status_of(directory);
	if (!entry) {
		return fmt::format("no directory {}", shown(directory));
	}
	if (entry->type != fs::Type::DIRECTORY) {
		return fmt::format("{} is not a directory", shown(directory));
	}
	if (entry->clearance < qos::runtime::clearance()) {
		return detail::clearance_refusal(directory, entry->clearance);
	}
	return std::nullopt;
}

std::optional<std::string> why_refused(const std::string_view path)
{
	if (auto reason = why_unchangeable(path)) {
		return reason;
	}
	return why_directory_unchangeable(path);
}

std::string why_directory_not_removed(const std::string_view path)
{
	fs::Entry entry;
	if (fs::entry(path, 0, entry)) {
		return "not empty";
	}
	if (volume_of(path) == path) {
		return "a mount point (umount takes it away)";
	}
	if (auto reason = why_refused(path)) {
		return *reason;
	}
	fs::Root root;
	if (volume_of(path).empty() && fs::root(root) && root.kind != fs::RootKind::FAT_DISK) {
		return "QOS's own volume keeps its directories";
	}
	return "refused by fs";
}

std::string shown(const std::string_view path)
{
	return fmt::format("/{}", path);
}

void report(const std::string_view program, const std::string_view given, const std::string_view reason)
{
	qos::runtime::println(qos::runtime::stream::err(), "{}: {}: {}", program, given, reason);
}

} // namespace filetools
