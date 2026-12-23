#pragma once

// pkg's cache on the data partition (layout.h): what `pkg update` fetched
// and what is installed, read and written under fs's lock on
// data/var/pkg/lock (shared for reading, exclusive for changes; held
// until pkg ends). Manifests are checked against their signatures again
// whenever they are read.

#include "records.h"
#include "resolver.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pkg {

// A manifest as it came, with its signature (manifest.sig)
struct SignedManifest {
	std::string text;
	std::string signature;
};

enum class Access : std::uint8_t {
	READ,	// a shared lock
	CHANGE,	// an exclusive lock
};

class Cache {
public:
	// The cache made where missing and locked (waits up to 30 s for another pkg)
	static std::expected<Cache, std::string> open(Access access);

	std::vector<std::string> package_names() const;
	std::optional<PackageState> state(std::string_view name) const;
	bool save_state(std::string_view name, const PackageState &state) const;

	// A version fetched: its manifest, signature and BinDist files
	bool save_version(std::string_view name, std::string_view version, std::string_view manifest,
		std::string_view signature, const std::vector<RemoteFile> &files) const;
	std::optional<std::vector<RemoteFile>> remote_files(std::string_view name, std::string_view version) const;
	// A fetched version's manifest and signature, as saved (not checked again)
	std::optional<SignedManifest> signed_manifest(std::string_view name, std::string_view version) const;

	// Every known version whose manifest is still validly signed and for
	// this release and arch; problems gets a line for each that isn't
	Catalogue catalogue(std::string_view release, std::string_view arch, std::vector<std::string> &problems) const;

	InstalledSet installed(std::vector<std::string> &problems) const;
	bool save_installed(const InstalledPackage &package) const;
	// The record gone, and the installed manifest with it
	bool forget_installed(std::string_view name) const;
	// The signed manifest of the version installed, kept beside the records
	// (layout::INSTALLED_MANIFESTS) after BinDist and the cache have
	// dropped that version
	bool save_installed_manifest(std::string_view name, const SignedManifest &manifest) const;
	std::optional<SignedManifest> installed_manifest(std::string_view name) const;

private:
	Cache() = default;
};

// A manifest's text, its signature checked first; why not otherwise
std::expected<Manifest, std::string> verified_manifest(std::string_view manifest_text, std::string_view signature);

} // namespace pkg
