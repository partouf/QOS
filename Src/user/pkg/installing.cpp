// Installing, removing and checking packages (see installing.h)
#include "installing.h"
#include "archive.h"
#include "files.h"
#include "layout.h"
#include "system_files.h"

#include "bindist/sha256.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/runtime/program.h"
#include "qos/signed_file.h"

#include <algorithm>
#include <ctime>
#include <optional>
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
	if (!fs::status(path, entry) || entry.clearance >= qos::runtime::clearance()) {
		return {};
	}
	return "/" + std::string{path} + " requires clearance " + std::to_string(entry.clearance) + ", pkg has clearance "
		+ std::to_string(qos::runtime::clearance()) + ": with clearance " + std::to_string(entry.clearance)
		+ " or lower, sudo pkg ...";
}

bool has_libraries(const Manifest &manifest)
{
	return std::ranges::any_of(manifest.files,
		[](const PackageFile &file) { return !file.is_system && file.path.starts_with("lib/"); });
}

bool is_on_volume(const PackageFile &file)
{
	return file.is_system && system_place_of(file.path) == SystemPlace::QOS_VOLUME;
}

// Where the archive puts a file: its place, but for the QOS volume pkg's
// /tmp, from where sbin/update takes it
std::string unpacked_place(const std::string_view package, const PackageFile &file)
{
	return is_on_volume(file) ? std::string{layout::SYSTEM_STAGING} + "/" + file.path : place_of(package, file);
}

// What is on the disk of a signed QKernel, for the record: its content,
// without the signature (sbin/update leaves it off)
std::optional<PackageFile> kernel_on_disk(const PackageFile &file, const std::string_view place)
{
	const auto text = files::read_whole(place);
	if (!text) {
		return std::nullopt;
	}
	const std::span bytes{reinterpret_cast<const std::uint8_t *>(text->data()), text->size()};
	if (bytes.size() < qos::signed_file::TRAILER_BYTES) {
		return std::nullopt;
	}
	const auto trailer = qos::signed_file::trailer_of(bytes.last(qos::signed_file::TRAILER_BYTES), bytes.size());
	if (!trailer) {
		return std::nullopt;
	}
	bindist::Sha256 digest;
	digest.add(std::as_bytes(bytes.first(trailer->content_size)));
	auto on_disk = file;
	on_disk.size = trailer->content_size;
	on_disk.sha256 = digest.finish();
	return on_disk;
}

// The installed package (other than name) with a system file at path; nullptr if none
const InstalledPackage *system_file_owner(const InstalledSet &installed, const std::string_view name, const std::string_view path)
{
	for (const auto &[other, package] : installed) {
		if (other != name && std::ranges::any_of(package.files,
				[path](const PackageFile &file) { return file.is_system && file.path == path; })) {
			return &package;
		}
	}
	return nullptr;
}

bool has_file(const Manifest &manifest, const PackageFile &wanted)
{
	return std::ranges::any_of(manifest.files,
		[&wanted](const PackageFile &file) { return file.path == wanted.path && file.is_system == wanted.is_system; });
}

// A system file of an installed version gone: from the QOS volume through
// sbin/update (with that version's manifest), from the data partition
// here
std::expected<void, std::string> remove_system_file(const PackageFile &file, const std::optional<SignedManifest> &manifest)
{
	if (is_on_volume(file)) {
		if (!manifest) {
			return std::unexpected("/" + file.path + ": no installed manifest to show sbin/update");
		}
		return system_files::remove(file.path, *manifest);
	}
	if (fs::exists(file.path) && !fs::remove(file.path)) {
		return std::unexpected("/" + file.path + ": can't be removed");
	}
	files::remove_empty_directories(files::directory_of(file.path), "data");
	return {};
}

std::string joined(const std::vector<std::string> &lines)
{
	std::string text;
	for (const auto &line : lines) {
		text += (text.empty() ? "" : "; ") + line;
	}
	return text;
}

// The SHA-256 of a file on the disk; empty if it can't be read
std::string sha256_of_file(const std::string_view path, const std::uint64_t size)
{
	bindist::Sha256 digest;
	std::vector<char> piece(PIECE);
	for (std::uint64_t offset = 0; offset < size;) {
		const auto got = fs::read(path, offset, piece);
		if (got == 0 || got == fs::FAILED) {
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
	const auto old = installed.find(manifest.name);
	const auto signed_manifest = cache.signed_manifest(manifest.name, manifest.version);
	if (!signed_manifest) {
		return std::unexpected(manifest.name + " " + manifest.version + ": its manifest isn't in the cache (pkg update)");
	}
	const bool has_volume_files = std::ranges::any_of(manifest.files, detail::is_on_volume);
	if (has_volume_files && qos::runtime::clearance() > programs::CLEARANCE_PRIVILEGED_USERS) {
		return std::unexpected(manifest.name + ": its files on the QOS volume go through sbin/update, which requires clearance 3: sudo pkg");
	}
	// System files: none another package has; one that was there before
	// (not this package's) is replaced, and the package can't be removed
	std::vector<std::string> replaced;
	for (const auto &file : manifest.files) {
		if (!file.is_system) {
			continue;
		}
		if (const auto *const owner = detail::system_file_owner(installed, manifest.name, file.path)) {
			return std::unexpected(manifest.name + ": /" + file.path + " is " + owner->name + "'s");
		}
		const bool was_replaced = old != installed.end() && std::ranges::contains(old->second.replaced, file.path);
		const bool was_own = old != installed.end() && std::ranges::any_of(old->second.files,
			[&file](const PackageFile &had) { return had.is_system && had.path == file.path; });
		if (was_replaced || (!was_own && fs::exists(file.path))) {
			replaced.push_back(file.path);
		}
	}
	if (!files::make_directories(directory)) {
		return std::unexpected(directory + ": can't be made");
	}
	archive::Places places;
	for (const auto &file : manifest.files) {
		places.emplace(file.path, detail::unpacked_place(manifest.name, file));
	}
	if (const auto unpacked = archive::unpack(archive_path, manifest, places); !unpacked) {
		return std::unexpected(manifest.name + ": " + unpacked.error());
	}
	static_cast<void>(fs::remove(archive_path));
	std::vector<std::string> failed;
	auto files_on_disk = manifest.files;
	const auto kernel = std::ranges::find_if(files_on_disk,
		[](const PackageFile &file) { return file.is_system && file.path == KERNEL_PATH; });
	if (kernel != files_on_disk.end()) {
		const auto &place = places.at(kernel->path);
		const auto on_disk = detail::kernel_on_disk(*kernel, place);
		const auto sent = on_disk ? system_files::install(kernel->path, place, *signed_manifest)
			: std::unexpected("/" + kernel->path + ": not signed");
		if (!sent) {	// the other files may need the new one: none installed, no record, so it can be tried again
			for (const auto &file : manifest.files) {
				if (detail::is_on_volume(file)) {
					static_cast<void>(fs::remove(places.at(file.path)));
				}
			}
			if (files::is_directory(directory) && files::names_in(directory).empty()) {
				static_cast<void>(fs::remove(directory));
			}
			return std::unexpected(manifest.name + ": not installed: " + sent.error());
		}
		*kernel = *on_disk;
	}
	// What the new version leaves out goes first: an fs of before 2026-12-30
	// has room for 25 files in bin/ and in sbin/, so a new one may need its place
	if (old != installed.end()) {
		const auto old_manifest = cache.installed_manifest(manifest.name);
		for (const auto &file : old->second.files) {
			if (!file.is_system || detail::has_file(manifest, file)) {
				continue;
			}
			if (const auto removed = detail::remove_system_file(file, old_manifest); !removed) {
				warnings.push_back(removed.error() + " (of " + manifest.name + " " + old->second.version + ")");
			}
		}
	}
	for (const auto &file : manifest.files) {
		const auto &place = places.at(file.path);
		if (detail::is_on_volume(file) && file.path == KERNEL_PATH) {
			static_cast<void>(fs::remove(place));
		} else if (detail::is_on_volume(file)) {
			if (const auto sent = system_files::install(file.path, place, *signed_manifest); !sent) {
				failed.push_back(sent.error());
			}
			static_cast<void>(fs::remove(place));
		} else if (file.is_executable && !fs::set_flags(place, fs::EXECUTABLE)) {
			warnings.push_back(place + ": can't be marked executable");
		}
	}
	InstalledPackage record{.name = manifest.name, .version = manifest.version, .reason = step.reason,
		.installed_at = static_cast<std::int64_t>(std::time(nullptr)), .provides = manifest.provides, .needs = manifest.needs,
		.commands = {}, .library_directory = {}, .files = files_on_disk, .replaced = replaced};
	if (old != installed.end()) {
		for (const auto &file : old->second.files) {
			if (!file.is_system && !detail::has_file(manifest, file)) {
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
	if (files::is_directory(directory) && files::names_in(directory).empty()) {
		static_cast<void>(fs::remove(directory));	// only system files
	}
	// The record even when a system file failed: verify shows which
	if (!cache.save_installed_manifest(manifest.name, *signed_manifest) || !cache.save_installed(record)) {
		return std::unexpected(manifest.name + ": installed, but its record can't be written");
	}
	if (!failed.empty()) {
		return std::unexpected(manifest.name + ": installed but for " + detail::joined(failed) + " (pkg verify " + manifest.name
			+ ")");
	}
	return record;
}

std::expected<void, std::string> remove(const Cache &cache, const InstalledPackage &package)
{
	if (!is_removable(package)) {
		return std::unexpected(why_not_removable(package));
	}
	const auto directory = layout::package_directory(package.name);
	const auto manifest = cache.installed_manifest(package.name);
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
		if (file.is_system) {
			if (const auto removed = detail::remove_system_file(file, manifest); !removed) {
				stayed.push_back(removed.error());
			}
			continue;
		}
		const auto path = directory + "/" + file.path;
		if (fs::exists(path) && !fs::remove(path)) {
			stayed.push_back(path);
		}
		files::remove_empty_directories(files::directory_of(path), directory);
	}
	if (files::is_directory(directory) && files::names_in(directory).empty()) {
		static_cast<void>(fs::remove(directory));
	}
	if (!stayed.empty()) {
		return std::unexpected("these couldn't be removed: " + detail::joined(stayed) + " (still installed)");
	}
	if (!cache.forget_installed(package.name)) {
		return std::unexpected("its record " + layout::installed_file(package.name) + " couldn't be removed");
	}
	return {};
}

bool is_removable(const InstalledPackage &package)
{
	return package.replaced.empty();
}

std::string why_not_removable(const InstalledPackage &package)
{
	std::string list;
	for (const auto &path : package.replaced) {
		list += (list.empty() ? "/" : ", /") + path;
	}
	return "it replaced what was there before (" + list + "): it can be upgraded, not removed";
}

std::string place_of(const std::string_view package, const PackageFile &file)
{
	return file.is_system ? file.path : layout::package_directory(package) + "/" + file.path;
}

std::vector<std::string> verify(const InstalledPackage &package)
{
	std::vector<std::string> problems;
	for (const auto &file : package.files) {
		const auto path = place_of(package.name, file);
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
