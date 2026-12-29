#pragma once

// A package's manifest (manifest.json, Docs/Packages.md): what it is, what
// it provides and needs, its archive and every file in it with its hash.
// It is what the signature (manifest.sig) covers: everything pkg installs
// is checked against it. Pure: the host test pkg reads it too.
//
//   {"format": 2, "name": "hello", "version": "1.0.100", "upstream": "1.0.1", "revision": 0,
//    "release": "qos-1", "arch": "x86_64", "summary": "...",
//    "description": "...", "category": "net",
//    "provides": [{"library": "libhello.so", "version": "1.0.100"}],
//    "needs": [{"library": "libgreet.so", "at_least": "1.0.0"}, {"library": "libz.so"},
//              {"module": "fs"}, {"export": "_ZN2fs4readE..."}, {"package": "zlib", "at_least": "1.3.100"}],
//    "commands": ["bin/hello"],
//    "archive": {"name": "greet-1.0.100.tar.gz", "size": 1234, "sha256": "..."},
//    "files": [{"path": "bin/hello", "size": 100, "sha256": "...", "executable": true},
//              {"path": "bin/linux", "size": 265264, "sha256": "...", "executable": true, "system": true}, ...]}
//
// A system file ("system": true) is installed at its path from the root
// instead of in the package's directory: on the QOS volume (bin/, sbin/,
// lib/, etc/: through sbin/update, which checks it against this manifest)
// or anywhere on the data partition but pkg's own places (pkg writes it).

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace pkg {

constexpr std::uint32_t MANIFEST_FORMAT = 2;

struct PackageFile {
	std::string path;	// relative to the package's directory (data/pkg/NAME/), or from the root (is_system)
	std::uint64_t size = 0;
	std::string sha256;	// lowercase hex
	bool is_executable = false;
	bool is_system = false;	// installed at path from the root (system_place_of)
};

struct Archive {
	std::string name;
	std::uint64_t size = 0;
	std::string sha256;
};

// What a package needs or provides: a shared library, a module, one of a
// module's exports or a package by name. In the manifest an object
// ({"library": "libz.so", "at_least": "1.3.0"}); in pkg's records and
// output text ("so:libz.so>=1.3.0", "module:fs", "export:_ZN...",
// "package:zlib", a provided "so:libgreet.so=1.0.0")
enum class NeedKind : std::uint8_t {
	LIBRARY,
	MODULE,
	EXPORT,
	PACKAGE,
};

struct Need {
	NeedKind kind;
	std::string name{};
	// A need: the lowest version that will do (empty: any); libraries and
	// packages only. A provided library: its version (the package's
	// unless the manifest says otherwise)
	std::string version{};

	bool operator==(const Need &) const = default;
};

struct Manifest {
	std::string name;
	std::string version;	// MAJOR.MINOR.PATCH (package_versions.h)
	std::string upstream;	// the upstream version it was built from; empty if not given
	std::uint64_t revision = 0;	// QOS's rebuild of that upstream version
	std::string release;
	std::string arch;
	std::string summary;	// one line
	std::string description;	// any length, lines; empty if not given
	std::string category;	// empty, or 1 to 32 of [a-z0-9-] ("net", "devel", "libs")
	std::vector<Need> provides;	// LIBRARY only, each with its version
	std::vector<Need> needs;
	std::vector<std::string> commands;	// files (bin/NAME) reachable by their name
	Archive archive;
	std::vector<PackageFile> files;
};

// The manifest in text, or why it isn't one
std::expected<Manifest, std::string> parse_manifest(std::string text);

// A need or a provided library in its text form ("so:libz.so>=1.3.0",
// "so:libgreet.so=1.0.0", "module:fs"), or why it isn't one
std::expected<Need, std::string> parse_need(std::string_view text);
std::string to_text(const Need &need, bool is_provided = false);

// Whether a package name is one this client takes: 3 to 50 of [a-z0-9-]
// (BinDist's application ids), not starting with '-'
bool is_package_name(std::string_view name);

// Whether path is a relative path inside a package: not empty, no leading
// '/', no "." or ".." part, no empty part, no '\\'
bool is_safe_path(std::string_view path);

// QKernel's path as a system file
constexpr std::string_view KERNEL_PATH = "QKernel";

// Where a system file's path puts it: on the QOS volume (KERNEL_PATH, or
// DIR/NAME, DIR bin, sbin, lib, etc or mods, NAME the QOS format's: 1 to 12 characters; not
// what pkg and sbin/update write there, etc/links.conf, etc/libpaths,
// etc/update.new), on the
// data partition (data/..., not under data/pkg/ or data/var/pkg/), or
// nowhere it may go
enum class SystemPlace : std::uint8_t {
	NONE,
	QOS_VOLUME,
	DATA,
};
SystemPlace system_place_of(std::string_view path);

// Whether a system file is QKernel or a module (mods/NAME): signed itself
// too, and used from the next boot
bool is_for_next_boot(std::string_view path);

// Whether a category is one this client takes: 1 to 32 of [a-z0-9-]
bool is_category(std::string_view category);

// Whether text is 64 lowercase hex digits
bool is_sha256(std::string_view text);

} // namespace pkg
