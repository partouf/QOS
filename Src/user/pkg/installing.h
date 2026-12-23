#pragma once

// Installing, removing and checking packages (Docs/Packages.md):
//
// - the archive is fetched into pkg's own /tmp (the memory layer: nothing
//   half-fetched lands on the data partition), its size and SHA-256
//   checked against the signed manifest (and BinDist's checksum);
// - it is unpacked into data/pkg/NAME (archive.h), files of an older
//   version that the new one hasn't are removed;
// - each command (manifest "commands") gets a link data/bin/NAME to
//   data/pkg/PACKAGE/bin/NAME (etc/links.conf, fs's links): data/bin is in
//   every program's $PATH, and sh starts the file the link leads to, so
//   QKernel finds the program's libraries in its own ../lib. Not with
//   is_linked false (pkg install --no-links): then only by its path;
// - a package with libraries (lib/) gets the line data/pkg/NAME/lib in
//   etc/libpaths, so other packages' programs find them too;
// - system files ("system": true) go to their place from the root: on the
//   QOS volume through sbin/update (system_files.h), on the data partition
//   written here; one that was there before, not a package's, is
//   replaced, and the package can't be removed afterwards;
// - the record data/var/pkg/installed/NAME, last, and the signed
//   manifest beside it (data/var/pkg/manifests/NAME).

#include "cache.h"
#include "records.h"
#include "resolver.h"

#include "bindist/client.h"

#include <expected>
#include <string>
#include <vector>

namespace pkg::installing {

// The step's archive fetched into /tmp (from the product update found it
// in); its path there
std::expected<std::string, std::string> fetch_archive(bindist::Client &client, const Cache &cache, const Step &step);

// The step installed from its archive (fetch_archive's), replacing an
// installed version; warnings get what didn't stop it (a link where
// someone else's file is, etc/links.conf or etc/libpaths not writable)
struct Choices {
	bool is_linked = true;	// links in data/bin for its commands (install --no-links: not)
	bool is_verbose = false;	// warnings with their reasons (pkg --verbose)
};
std::expected<InstalledPackage, std::string> install(const Cache &cache, const Step &step, std::string_view archive_path,
	const InstalledSet &installed, const Choices &choices, std::vector<std::string> &warnings);

// Its files, links, etc/libpaths line and record gone; refused if it
// replaced files that were there before (is_removable)
std::expected<void, std::string> remove(const Cache &cache, const InstalledPackage &package);

// Whether it may be removed: not if it replaced a system file that no
// package had (the user's choice: bin/linux of the image stays replaced)
bool is_removable(const InstalledPackage &package);
std::string why_not_removable(const InstalledPackage &package);

// Where a package's file is: its directory, or a system file's place
std::string place_of(std::string_view package, const PackageFile &file);

// Each installed file that is missing or differs from the record
std::vector<std::string> verify(const InstalledPackage &package);

// The command names a package's links have (the last part of "bin/NAME")
std::string command_name(std::string_view command_path);

} // namespace pkg::installing
