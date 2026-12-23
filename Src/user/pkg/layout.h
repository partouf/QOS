#pragma once

// Where pkg keeps what (Docs/Packages.md), all on the data partition but
// etc/libpaths:
//
//   data/pkg/NAME/...                 an installed package's files, as in its archive (bin/, lib/, share/)
//   data/bin/COMMAND                  a launcher for a package's command (a script, #!/bin/sh)
//   data/var/pkg/lock                 the cache's lock (fs's file locks)
//   data/var/pkg/packages/NAME/state  what `pkg update` last saw (records.h)
//   data/var/pkg/packages/NAME/VERSION/{manifest.json,manifest.sig,files}
//   data/var/pkg/installed/NAME       an installed package's record (records.h)
//   tmp/NAME-VERSION.tar.gz           an archive while it is installed: in the program's own
//                                     memory layer (/tmp), never on the data partition
//   etc/libpaths                      a line data/pkg/NAME/lib for each package with libraries

#include <string>
#include <string_view>
#include <vector>

namespace pkg::layout {

constexpr std::string_view CACHE = "data/var/pkg";
constexpr std::string_view LOCK_FILE = "data/var/pkg/lock";
constexpr std::string_view PACKAGE_STATES = "data/var/pkg/packages";
constexpr std::string_view INSTALLED = "data/var/pkg/installed";
constexpr std::string_view DOWNLOADS = "tmp";	// pkg's own memory layer (fs::Layer::MEMORY)
constexpr std::string_view PACKAGES_ROOT = "data/pkg/";
constexpr std::string_view COMMANDS = "data/bin";
constexpr std::string_view SYSTEM_LIBRARIES = "lib";
constexpr std::string_view LIBRARY_PATHS = "etc/libpaths";	// QKernel's (Docs/SharedLibraries.md)
// The settings: a local one first (another server, a test), then the image's
constexpr std::string_view LOCAL_SETTINGS = "data/etc/bindist.conf";
constexpr std::string_view SETTINGS = "etc/bindist.conf";

std::string package_directory(std::string_view name);
std::string state_file(std::string_view name);
std::string version_directory(std::string_view name, std::string_view version);
std::string installed_file(std::string_view name);

// The directories etc/libpaths lists, in order
std::vector<std::string> library_path_lines();
// directory added to etc/libpaths (at its end) unless it is there; false
// if the file can't be written
bool add_library_directory(std::string_view directory);
// directory's lines taken out of etc/libpaths
bool remove_library_directory(std::string_view directory);

} // namespace pkg::layout
