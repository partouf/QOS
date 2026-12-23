#pragma once

// The records pkg keeps in its cache (data/var/pkg, Docs/Packages.md), as
// text: a line each, a word and its values; a value that may hold spaces
// (a path, a file name) comes last. Pure: the host test pkg reads them.
//
// packages/NAME/state           what `pkg update` last saw of a package
//   application greet
//   refreshed 1766448000
//   version 1.3.101 enabled
//   version 1.3.100 withdrawn
// packages/NAME/VERSION/files   that version's files on BinDist
//   file FILE_ID SIZE SHA256 NAME
// installed/NAME                an installed package
//   name greet
//   version 1.3.101
//   reason explicit                      (or dependency)
//   installed 1766448000
//   provides so:libgreet.so
//   needs so:libz.so
//   command hello                        (a launcher data/bin/hello)
//   library-directory data/pkg/greet/lib (a line of etc/libpaths)
//   file SIZE SHA256 x PATH              (x: executable, -: not; xs, -s: a system
//                                         file, PATH from the root)
//   replaced bin/linux                   (a system file that was there before, not a package's:
//                                         the package can't be removed)

#include "manifest.h"

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace pkg {

struct VersionEntry {
	std::string version;		// the package's, BinDist's too (package_versions.h)
	bool is_withdrawn = false;	// disabled on BinDist, or gone
};

struct PackageState {
	std::string application_id;
	std::int64_t refreshed = 0;	// seconds since 1970
	std::vector<VersionEntry> versions;
};

struct RemoteFile {
	std::string id;
	std::uint64_t size = 0;
	std::string sha256;	// empty: the service gave none ("-")
	std::string name;
};

enum class Reason : std::uint8_t {
	EXPLICIT,	// asked for by name
	DEPENDENCY,	// pulled in for another package: autoremove may take it
};

struct InstalledPackage {
	std::string name;
	std::string version;
	Reason reason = Reason::EXPLICIT;
	std::int64_t installed_at = 0;
	std::vector<Need> provides;
	std::vector<Need> needs;
	std::vector<std::string> commands;	// its commands ("bin/lua") linked from data/bin
	bool is_linked = true;	// false: installed with --no-links, its commands reached only in data/pkg/NAME/bin
	std::string library_directory;		// the line added to etc/libpaths; empty if none
	std::vector<PackageFile> files;
	std::vector<std::string> replaced{};	// system files it replaced that no package had: no remove
};

std::string format_state(const PackageState &state);
std::expected<PackageState, std::string> parse_state(std::string_view text);

std::string format_remote_files(const std::vector<RemoteFile> &files);
std::expected<std::vector<RemoteFile>, std::string> parse_remote_files(std::string_view text);

std::string format_installed(const InstalledPackage &package);
std::expected<InstalledPackage, std::string> parse_installed(std::string_view text);

} // namespace pkg
