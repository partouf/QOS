// Installing, removing and checking packages (see installing.h)
#include "installing.h"
#include "archive.h"
#include "files.h"
#include "layout.h"

#include "bindist/sha256.h"

#include "qos/modules/fs.h"

#include <algorithm>
#include <ctime>
#include <set>
#include <span>

namespace pkg::installing::detail {

constexpr std::size_t PIECE = 64 * 1024;

std::string launcher_path(const std::string_view command)
{
	return std::string{layout::COMMANDS} + "/" + command_name(command);
}

// The marker line of a launcher made for package
std::string launcher_mark(const std::string_view package)
{
	return "# pkg: " + std::string{package} + "\n";
}

std::string launcher_text(const std::string_view package, const std::string_view command)
{
	return "#!/bin/sh\n" + launcher_mark(package) + "/" + layout::package_directory(package) + "/" + std::string{command}
		+ " $@\n";
}

// Whether path is free for package's launcher: nothing there, or one of its own
bool is_launcher_place_free(const std::string_view path, const std::string_view package)
{
	if (!fs::exists(path)) {
		return true;
	}
	const auto text = files::read_whole(path);
	return text && text->starts_with("#!/bin/sh\n" + launcher_mark(package));
}

bool make_launcher(const std::string_view package, const std::string_view command)
{
	const auto path = launcher_path(command);
	return files::make_directories(layout::COMMANDS) && files::write_whole(path, launcher_text(package, command))
		&& fs::set_flags(path, fs::EXECUTABLE);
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
	const InstalledSet &installed, std::vector<std::string> &warnings)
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
			if (std::ranges::find(manifest.commands, command) == manifest.commands.end()
				&& detail::is_launcher_place_free(detail::launcher_path(command), manifest.name)) {
				static_cast<void>(fs::remove(detail::launcher_path(command)));
			}
		}
	}
	for (const auto &command : manifest.commands) {
		const auto path = detail::launcher_path(command);
		if (!detail::is_launcher_place_free(path, manifest.name)) {
			warnings.push_back(path + ": already there and not " + manifest.name + "'s: no launcher (run /" + directory + "/"
				+ command + ")");
		} else if (!detail::make_launcher(manifest.name, command)) {
			warnings.push_back(path + ": the launcher can't be made");
		} else {
			record.commands.push_back(command);
		}
	}
	if (detail::has_libraries(manifest)) {
		const auto libraries = directory + "/lib";
		if (layout::add_library_directory(libraries)) {
			record.library_directory = libraries;
		} else {
			warnings.push_back(std::string{layout::LIBRARY_PATHS} + " can't be written: " + manifest.name
				+ "'s libraries are found only by its own programs");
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
		const auto path = detail::launcher_path(command);
		if (detail::is_launcher_place_free(path, package.name) && fs::exists(path) && !fs::remove(path)) {
			stayed.push_back(path);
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
		if (!detail::is_launcher_place_free(detail::launcher_path(command), package.name)
			|| !fs::exists(detail::launcher_path(command))) {
			problems.push_back(detail::launcher_path(command) + ": the launcher is missing or not " + package.name + "'s");
		}
	}
	return problems;
}

} // namespace pkg::installing
