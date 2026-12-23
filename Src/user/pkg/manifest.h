#pragma once

// A package's manifest (manifest.json, Docs/Packages.md): what it is, what
// it provides and needs, its archive and every file in it with its hash.
// It is what the signature (manifest.sig) covers: everything pkg installs
// is checked against it. Pure: the host test pkg reads it too.
//
//   {"format": 1, "name": "greet", "version": "1.0.100", "upstream": "1.0.1", "revision": 0,
//    "release": "qos-1", "arch": "x86_64",
//    "summary": "...", "provides": ["so:libgreet.so"], "needs": ["so:libz.so", "module:fs", "export:_ZN2fs4readE..."],
//    "commands": ["bin/hello"],
//    "archive": {"name": "greet-1.0.100.tar.gz", "size": 1234, "sha256": "..."},
//    "files": [{"path": "bin/hello", "size": 100, "sha256": "...", "executable": true}, ...]}

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace pkg {

constexpr std::uint32_t MANIFEST_FORMAT = 1;

struct PackageFile {
	std::string path;	// relative to the package's directory (data/pkg/NAME/)
	std::uint64_t size = 0;
	std::string sha256;	// lowercase hex
	bool is_executable = false;
};

struct Archive {
	std::string name;
	std::uint64_t size = 0;
	std::string sha256;
};

// What a package needs or provides: "so:libz.so" (a shared library),
// "module:fs" (a module), "export:_ZN2fs4readE..." (one of a module's
// exports), "package:zlib" (a package by name)
enum class NeedKind : std::uint8_t {
	LIBRARY,
	MODULE,
	EXPORT,
	PACKAGE,
};

struct Need {
	NeedKind kind;
	std::string name;

	bool operator==(const Need &) const = default;
};

struct Manifest {
	std::string name;
	std::string version;	// MAJOR.MINOR.PATCH (package_versions.h)
	std::string upstream;	// the upstream version it was built from; empty if not given
	std::uint64_t revision = 0;	// QOS's rebuild of that upstream version
	std::string release;
	std::string arch;
	std::string summary;
	std::vector<Need> provides;	// LIBRARY only
	std::vector<Need> needs;
	std::vector<std::string> commands;	// files (bin/NAME) reachable by their name
	Archive archive;
	std::vector<PackageFile> files;
};

// The manifest in text, or why it isn't one
std::expected<Manifest, std::string> parse_manifest(std::string text);

// "so:libz.so" as a Need; nullopt-like error for anything else
std::expected<Need, std::string> parse_need(std::string_view text);
std::string to_text(const Need &need);

// Whether a package name is one this client takes: 3 to 50 of [a-z0-9-]
// (BinDist's application ids), not starting with '-'
bool is_package_name(std::string_view name);

// Whether path is a relative path inside a package: not empty, no leading
// '/', no "." or ".." part, no empty part, no '\\'
bool is_safe_path(std::string_view path);

// Whether text is 64 lowercase hex digits
bool is_sha256(std::string_view text);

} // namespace pkg
