// Installing, removing and checking packages (see installing.h)
#include "installing.h"
#include "archive.h"
#include "files.h"
#include "layout.h"

#include "bindist/sha256.h"

#include "qos/modules/fs.h"
#include "qos/runtime/program.h"

#include <algorithm>
#include <ctime>
#include <set>
#include <span>

namespace pkg::installing::detail {

constexpr std::size_t PIECE = 64 * 1024;

// Where a command's link is: data/bin/NAME
std::string link_path(const std::string_view command)
{
	return std::string{layout::COMMANDS} + "/" + command_name(command);
}

// What a command's link leads to: data/pkg/PACKAGE/bin/NAME
std::string link_target(const std::string_view package, const std::string_view command)
{
	return layout::package_directory(package) + "/" + std::string{command};
}

// Whether path is a launcher script an earlier pkg made for package (a
// file "#!/bin/sh\n# pkg: PACKAGE\n..."): replaced by a link
bool is_old_launcher(const std::string_view path, const std::string_view package)
{
	fs::Entry entry;
	if (!fs::status(path, entry) || entry.type != fs::Type::REGULAR) {
		return false;
	}
	const auto text = files::read_whole(path);
	return text && text->starts_with("#!/bin/sh\n# pkg: " + std::string{package} + "\n");
}

// Whether the link at path is package's (it leads into data/pkg/PACKAGE/)
bool is_own_link(const std::string_view path, const std::string_view package)
{
	const auto target = layout::link_target(path);
	return target && target->starts_with(layout::package_directory(package) + "/");
}

// Whether path is free for package's link: nothing there, a link of its
// own or a launcher an earlier pkg made for it
bool is_link_place_free(const std::string_view path, const std::string_view package)
{
	fs::Entry entry;
	return !fs::status(path, entry) || is_own_link(path, package) || is_old_launcher(path, package);
}

// The command's link made (an old launcher of the package's removed first)
bool make_link(const std::string_view package, const std::string_view command)
{
	const auto path = link_path(command);
	if (is_old_launcher(path, package) && !fs::remove(path)) {
		return false;
	}
	return files::make_directories(layout::COMMANDS) && layout::add_link(path, link_target(package, command));
}

// The package's link (or old launcher) at path gone; true if nothing of
// the package's is left there
bool remove_link(const std::string_view path, const std::string_view package)
{
	if (is_old_launcher(path, package)) {
		return fs::remove(path);
	}
	return !is_own_link(path, package) || layout::remove_link(path);
}

// Why this program can't change a file of etc/ (links.conf, libpaths), as
// a hint; empty if it may
std::string why_not_writable(const std::string_view path)
{
	fs::Entry entry;
	if (!fs::status(path, entry) || entry.group >= qos::runtime::group()) {
		return {};
	}
	return "/" + std::string{path} + " is group " + std::to_string(entry.group) + "'s, pkg runs in group "
		+ std::to_string(qos::runtime::group()) + ": as group " + std::to_string(entry.group)
		+ " or lower, sudo pkg ...";
}

bool has_libraries(const Manifest &manifest)
{
	return std::ranges::any_of(manifest.files, [](const PackageFile &file) { return file.path.starts_with("lib/"); });
}

// The SHA-256 of a file on the disk; empty if it can't be read
std::string sha256_of_file(const std::string_view path, const std::uint32_t size)
{
	bindist::Sha256 digest;
	std::vector<char> piece(PIECE);
	for (std::uint32_t offset = 0; offset < size;) {
		const auto got = fs::read(path, offset, piece);
		if (got == 0 || got == fs::NO_SIZE) {
			return {};
		}
		digest.add(std::as_bytes(std::span{piece}.first(got)));
		offset += got;
	}
	return digest.finish();
}

} // namespace pkg::installing::detail

namespace pkg::installing {

std::string command_name(const std::string_view command_path)
{
	const auto slash = command_path.rfind('/');
	return std::string{slash == std::string_view::npos ? command_path : command_path.substr(slash + 1)};
}

std::expected<std::string, std::string> fetch_archive(bindist::Client &client, const Cache &cache, const Step &step)
{
	const auto &manifest = step.manifest;
	const auto state = cache.state(manifest.name);
	if (!state) {
		return std::unexpected(manifest.name + ": the cache has no state (pkg update)");
	}
	const auto remote = cache.remote_files(manifest.name, manifest.version);
	if (!remote) {
		return std::unexpected(manifest.name + " " + manifest.version + ": the cache has no file list (pkg update)");
	}
	const auto file = std::ranges::find(*remote, manifest.archive.name, &RemoteFile::name);
	if (file == remote->end()) {
		return std::unexpected(manifest.name + " " + manifest.version + ": no file " + manifest.archive.name + " on BinDist");
	}
	if (!file->sha256.empty() && file->sha256 != manifest.archive.sha256) {
		return std::unexpected(manifest.archive.name + ": BinDist's checksum isn't the manifest's");
	}
	fs::Space room{};
	if (fs::space(layout::DOWNLOADS, room) && manifest.archive.size > room.free * room.unit) {
		return std::unexpected(manifest.archive.name + ": " + std::to_string(manifest.archive.size) + " bytes, /tmp has room for "
			+ std::to_string(room.free * room.unit) + " (pkg's memory limit)");
	}
	const auto link = client.download_link(state->application_id, manifest.version, file->id);
	if (!link) {
		return std::unexpected(manifest.archive.name + ": " + bindist::describe(link.error()));
	}
	const auto path = std::string{layout::DOWNLOADS} + "/" + manifest.name + "-" + manifest.version + ".tar.gz";
	const auto got = client.download(*link, path, {.size = manifest.archive.size, .sha256 = manifest.archive.sha256});
	if (!got) {
		return std::unexpected(manifest.archive.name + ": " + bindist::describe(got.error()));
	}
	return path;
}

std::expected<InstalledPackage, std::string> install(const Cache &cache, const Step &step, const std::string_view archive_path,
	const InstalledSet &installed, const Choices &choices, std::vector<std::string> &warnings)
{
	const auto &manifest = step.manifest;
	const auto directory = layout::package_directory(manifest.name);
	if (!files::make_directories(directory)) {
		return std::unexpected(directory + ": can't be made");
	}
	if (const auto unpacked = archive::unpack(archive_path, manifest, directory); !unpacked) {
		return std::unexpected(manifest.name + ": " + unpacked.error());
	}
	static_cast<void>(fs::remove(archive_path));
	for (const auto &file : manifest.files) {
		if (file.is_executable && !fs::set_flags(directory + "/" + file.path, fs::EXECUTABLE)) {
			warnings.push_back(directory + "/" + file.path + ": can't be marked executable");
		}
	}
	InstalledPackage record{.name = manifest.name, .version = manifest.version, .reason = step.reason,
		.installed_at = static_cast<std::int64_t>(std::time(nullptr)), .provides = manifest.provides, .needs = manifest.needs,
		.commands = {}, .library_directory = {}, .files = manifest.files};
	const auto old = installed.find(manifest.name);
	if (old != installed.end()) {
		std::set<std::string> kept;
		for (const auto &file : manifest.files) {
			kept.insert(file.path);
		}
		for (const auto &file : old->second.files) {
			if (!kept.contains(file.path)) {
				const auto path = directory + "/" + file.path;
				static_cast<void>(fs::remove(path));
				files::remove_empty_directories(files::directory_of(path), directory);
			}
		}
		for (const auto &command : old->second.commands) {
			if (!choices.is_linked || std::ranges::find(manifest.commands, command) == manifest.commands.end()) {
				static_cast<void>(detail::remove_link(detail::link_path(command), manifest.name));
			}
		}
	}
	record.is_linked = choices.is_linked;
	std::vector<std::string> unlinked;
	for (const auto &command : choices.is_linked ? manifest.commands : std::vector<std::string>{}) {
		const auto path = detail::link_path(command);
		if (!detail::is_link_place_free(path, manifest.name)) {
			warnings.push_back("/" + path + ": already there and not " + manifest.name + "'s: no link (run /" + directory + "/"
				+ command + ")");
		} else if (!detail::make_link(manifest.name, command)) {
			unlinked.push_back("/" + directory + "/" + command);
		} else {
			record.commands.push_back(command);
		}
	}
	if (!unlinked.empty() && !choices.is_verbose) {
		warnings.push_back(manifest.name + ": not linked in /" + std::string{layout::COMMANDS} + " (needs sudo; -v: why)");
	} else if (!unlinked.empty()) {
		auto why = detail::why_not_writable(fs::LINKS_FILE);
		std::string list;
		for (const auto &path : unlinked) {
			list += (list.empty() ? "" : ", ") + path;
		}
		warnings.push_back("no link in /" + std::string{layout::COMMANDS} + " (run " + list + "): "
			+ (why.empty() ? "/" + std::string{fs::LINKS_FILE} + " can't be changed" : why));
	}
	if (detail::has_libraries(manifest)) {
		const auto libraries = directory + "/lib";
		if (layout::add_library_directory(libraries)) {
			record.library_directory = libraries;
		} else {
			const auto why = detail::why_not_writable(layout::LIBRARY_PATHS);
			warnings.push_back(!choices.is_verbose
				? manifest.name + ": libraries only for its own programs (needs sudo; -v: why)"
				: "/" + std::string{layout::LIBRARY_PATHS} + " can't be written: " + manifest.name
					+ "'s libraries are found only by its own programs" + (why.empty() ? "" : " (" + why + ")"));
		}
	}
	if (!cache.save_installed(record)) {
		return std::unexpected(manifest.name + ": installed, but its record can't be written");
	}
	return record;
}

std::expected<void, std::string> remove(const Cache &cache, const InstalledPackage &package)
{
	const auto directory = layout::package_directory(package.name);
	std::vector<std::string> stayed;
	for (const auto &command : package.commands) {
		const auto path = detail::link_path(command);
		if (!detail::remove_link(path, package.name)) {
			stayed.push_back(path + " (its link)");
		}
	}
	if (!package.library_directory.empty() && !layout::remove_library_directory(package.library_directory)) {
		stayed.push_back(std::string{layout::LIBRARY_PATHS} + " (its line " + package.library_directory + ")");
	}
	for (const auto &file : package.files) {
		const auto path = directory + "/" + file.path;
		if (fs::exists(path) && !fs::remove(path)) {
			stayed.push_back(path);
		}
		files::remove_empty_directories(files::directory_of(path), directory);
	}
	if (files::is_directory(directory) && files::names_in(directory).empty()) {
		static_cast<void>(fs::remove(directory));
	}
	if (!cache.forget_installed(package.name)) {
		stayed.push_back(layout::installed_file(package.name));
	}
	if (!stayed.empty()) {
		std::string list;
		for (const auto &path : stayed) {
			list += (list.empty() ? "" : ", ") + path;
		}
		return std::unexpected("these couldn't be removed: " + list);
	}
	return {};
}

std::vector<std::string> verify(const InstalledPackage &package)
{
	std::vector<std::string> problems;
	const auto directory = layout::package_directory(package.name);
	for (const auto &file : package.files) {
		const auto path = directory + "/" + file.path;
		fs::Entry entry;
		if (!fs::status(path, entry) || entry.type != fs::Type::REGULAR) {
			problems.push_back(path + ": missing");
		} else if (entry.size != file.size) {
			problems.push_back(path + ": " + std::to_string(entry.size) + " bytes, not " + std::to_string(file.size));
		} else if (detail::sha256_of_file(path, entry.size) != file.sha256) {
			problems.push_back(path + ": changed (SHA-256)");
		} else if (file.is_executable && (entry.flags & fs::EXECUTABLE) == 0) {
			problems.push_back(path + ": not executable");
		}
	}
	for (const auto &command : package.commands) {
		const auto path = detail::link_path(command);
		if (layout::link_target(path) != detail::link_target(package.name, command)) {
			problems.push_back("/" + path + ": the link is missing or not " + package.name + "'s");
		}
	}
	return problems;
}

} // namespace pkg::installing
