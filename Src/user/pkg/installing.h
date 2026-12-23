#pragma once

// Installing, removing and checking packages (Docs/Packages.md):
//
// - the archive is fetched into pkg's own /tmp (the memory layer: nothing
//   half-fetched lands on the data partition), its size and SHA-256
//   checked against the signed manifest (and BinDist's checksum);
// - it is unpacked into data/pkg/NAME (archive.h), files of an older
//   version that the new one hasn't are removed;
// - each command (manifest "commands") gets a launcher data/bin/NAME, a
//   script that runs data/pkg/PACKAGE/bin/NAME with its arguments: data/bin
//   is in every program's $PATH, and the program itself still runs from
//   its own directory, so QKernel finds its libraries in ../lib;
// - a package with libraries (lib/) gets the line data/pkg/NAME/lib in
//   etc/libpaths, so other packages' programs find them too;
// - the record data/var/pkg/installed/NAME, last.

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
// installed version; warnings get what didn't stop it (a launcher that
// would replace someone else's file, etc/libpaths not writable)
std::expected<InstalledPackage, std::string> install(const Cache &cache, const Step &step, std::string_view archive_path,
	const InstalledSet &installed, std::vector<std::string> &warnings);

// Its files, launchers, etc/libpaths line and record gone
std::expected<void, std::string> remove(const Cache &cache, const InstalledPackage &package);

// Each installed file that is missing or differs from the record
std::vector<std::string> verify(const InstalledPackage &package);

// The command names a package's launchers have (the last part of "bin/NAME")
std::string command_name(std::string_view command_path);

} // namespace pkg::installing
