// pkg's cache (see cache.h)
#include "cache.h"
#include "files.h"
#include "layout.h"
#include "signatures.h"

#include "qos/modules/fs.h"

namespace pkg::detail {

constexpr std::uint32_t LOCK_WAIT_MS = 30000;
constexpr std::uint64_t LOCK_OWNER = 1;	// pkg's one owner id for fs's locks

} // namespace pkg::detail

namespace pkg {

std::expected<Manifest, std::string> verified_manifest(const std::string_view manifest_text, const std::string_view signature)
{
	if (const auto checked = signatures::check(manifest_text, signature); !checked) {
		return std::unexpected("signature: " + checked.error());
	}
	return parse_manifest(std::string{manifest_text});
}

std::expected<Cache, std::string> Cache::open(const Access access)
{
	for (const auto directory : {layout::PACKAGE_STATES, layout::INSTALLED}) {
		if (!files::make_directories(directory)) {
			return std::unexpected(std::string{directory} + ": can't be made (no data partition?)");
		}
	}
	if (!fs::exists(layout::LOCK_FILE) && !fs::create(layout::LOCK_FILE)) {
		return std::unexpected(std::string{layout::LOCK_FILE} + ": can't be made");
	}
	const fs::LockRequest request{.owner = detail::LOCK_OWNER, .start = 0, .length = fs::TO_THE_END,
		.kind = access == Access::CHANGE ? fs::LockKind::EXCLUSIVE : fs::LockKind::SHARED, .reserved = 0};
	fs::LockAnswer answer{};
	switch (fs::wait_for_lock(layout::LOCK_FILE, request, answer, detail::LOCK_WAIT_MS)) {
	case fs::LockResult::DONE:
		return Cache{};
	case fs::LockResult::BUSY:
		return std::unexpected("the cache is locked by program " + std::to_string(answer.program) + " (another pkg?)");
	case fs::LockResult::NOT_A_FILE:
	case fs::LockResult::BAD_REQUEST:
		break;
	}
	return std::unexpected(std::string{layout::LOCK_FILE} + ": can't be locked");
}

std::vector<std::string> Cache::package_names() const
{
	std::vector<std::string> names;
	for (auto &name : files::names_in(layout::PACKAGE_STATES)) {
		if (is_package_name(name)) {
			names.push_back(std::move(name));
		}
	}
	return names;
}

std::optional<PackageState> Cache::state(const std::string_view name) const
{
	const auto text = files::read_whole(layout::state_file(name));
	if (!text) {
		return std::nullopt;
	}
	auto state = parse_state(*text);
	return state ? std::optional{std::move(*state)} : std::nullopt;
}

bool Cache::save_state(const std::string_view name, const PackageState &state) const
{
	const auto path = layout::state_file(name);
	return files::make_directories(files::directory_of(path)) && files::write_whole(path, format_state(state));
}

bool Cache::save_version(const std::string_view name, const std::string_view version, const std::string_view manifest,
	const std::string_view signature, const std::vector<RemoteFile> &remote) const
{
	const auto directory = layout::version_directory(name, version);
	return files::make_directories(directory) && files::write_whole(directory + "/manifest.json", manifest)
		&& files::write_whole(directory + "/manifest.sig", signature)
		&& files::write_whole(directory + "/files", format_remote_files(remote));
}

std::optional<std::vector<RemoteFile>> Cache::remote_files(const std::string_view name, const std::string_view version) const
{
	const auto text = files::read_whole(layout::version_directory(name, version) + "/files");
	if (!text) {
		return std::nullopt;
	}
	auto remote = parse_remote_files(*text);
	return remote ? std::optional{std::move(*remote)} : std::nullopt;
}

std::optional<SignedManifest> Cache::signed_manifest(const std::string_view name, const std::string_view version) const
{
	const auto directory = layout::version_directory(name, version);
	auto text = files::read_whole(directory + "/manifest.json");
	auto signature = files::read_whole(directory + "/manifest.sig");
	if (!text || !signature) {
		return std::nullopt;
	}
	return SignedManifest{std::move(*text), std::move(*signature)};
}

Catalogue Cache::catalogue(const std::string_view release, const std::string_view arch, std::vector<std::string> &problems) const
{
	Catalogue catalogue;
	for (const auto &name : package_names()) {
		const auto known = state(name);
		if (!known) {
			problems.push_back(name + ": its state can't be read");
			continue;
		}
		for (const auto &entry : known->versions) {
			const auto directory = layout::version_directory(name, entry.version);
			const auto manifest_text = files::read_whole(directory + "/manifest.json");
			const auto signature = files::read_whole(directory + "/manifest.sig");
			if (!manifest_text || !signature) {
				problems.push_back(name + " " + entry.version + ": no manifest in the cache");
				continue;
			}
			auto manifest = verified_manifest(*manifest_text, *signature);
			if (!manifest) {
				problems.push_back(name + " " + entry.version + ": " + manifest.error());
				continue;
			}
			if (manifest->name != name || manifest->version != entry.version || manifest->release != release
				|| manifest->arch != arch) {
				problems.push_back(name + " " + entry.version + ": the manifest is for another package, release or arch");
				continue;
			}
			catalogue[name].push_back({.manifest = std::move(*manifest), .is_withdrawn = entry.is_withdrawn});
		}
	}
	return catalogue;
}

InstalledSet Cache::installed(std::vector<std::string> &problems) const
{
	InstalledSet installed;
	for (const auto &name : files::names_in(layout::INSTALLED)) {
		if (name.ends_with(".new")) {
			continue;
		}
		const auto text = files::read_whole(layout::installed_file(name));
		if (!text) {
			problems.push_back("installed/" + name + ": can't be read");
			continue;
		}
		auto package = parse_installed(*text);
		if (!package || package->name != name) {
			problems.push_back("installed/" + name + ": " + (package ? std::string{"another name inside"} : package.error()));
			continue;
		}
		installed.emplace(name, std::move(*package));
	}
	return installed;
}

bool Cache::save_installed(const InstalledPackage &package) const
{
	return files::write_whole(layout::installed_file(package.name), format_installed(package));
}

bool Cache::forget_installed(const std::string_view name) const
{
	const auto manifests = layout::installed_manifest_directory(name);
	if (files::is_directory(manifests)) {
		static_cast<void>(files::remove_tree(manifests));
	}
	return fs::remove(layout::installed_file(name));
}

bool Cache::save_installed_manifest(const std::string_view name, const SignedManifest &manifest) const
{
	const auto directory = layout::installed_manifest_directory(name);
	return files::make_directories(directory) && files::write_whole(directory + "/manifest.json", manifest.text)
		&& files::write_whole(directory + "/manifest.sig", manifest.signature);
}

std::optional<SignedManifest> Cache::installed_manifest(const std::string_view name) const
{
	const auto directory = layout::installed_manifest_directory(name);
	auto text = files::read_whole(directory + "/manifest.json");
	auto signature = files::read_whole(directory + "/manifest.sig");
	if (!text || !signature) {
		return std::nullopt;
	}
	return SignedManifest{std::move(*text), std::move(*signature)};
}

} // namespace pkg
