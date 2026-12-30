#pragma once

// Where pkg keeps what (Docs/Packages.md), all on the data partition but
// etc/libpaths and etc/links.conf:
//
//   data/pkg/NAME/...                 an installed package's files, as in its archive (bin/, lib/, share/)
//   data/bin/COMMAND                  a link (etc/links.conf) to a package's command, data/pkg/NAME/bin/COMMAND
//   data/var/pkg/lock                 the cache's lock (fs's file locks)
//   data/var/pkg/packages/NAME/state  what `pkg update` last saw (records.h)
//   data/var/pkg/packages/NAME/VERSION/{manifest.json,manifest.sig,files}
//   data/var/pkg/installed/NAME       an installed package's record (records.h)
//   data/var/pkg/manifests/NAME/{manifest.json,manifest.sig}
//                                     an installed package's signed manifest: what sbin/update
//                                     checks when its files on the QOS volume are removed
//   tmp/system/PATH                   a system file for the QOS volume, until sbin/update took it
//   tmp/NAME-VERSION.tar.gz           an archive while it is installed: in the program's own
//                                     memory layer (/tmp), never on the data partition
//   data/var/pkg/ubuntu/{state,SUITE-COMPONENT}
//                                     Ubuntu's package lists (ubuntu/)
//   data/linux/...                    Ubuntu's packages, their record too (ubuntu/dpkg_database.h)
//   etc/libpaths                      a line data/pkg/NAME/lib for each package with libraries
//   etc/links.conf                    a line "data/bin/COMMAND data/pkg/NAME/bin/COMMAND" for each command

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pkg::layout {

constexpr std::string_view CACHE = "data/var/pkg";
constexpr std::string_view LOCK_FILE = "data/var/pkg/lock";
constexpr std::string_view PACKAGE_STATES = "data/var/pkg/packages";
constexpr std::string_view INSTALLED = "data/var/pkg/installed";
constexpr std::string_view INSTALLED_MANIFESTS = "data/var/pkg/manifests";
constexpr std::string_view UBUNTU_LISTS = "data/var/pkg/ubuntu";
constexpr std::string_view SYSTEM_STAGING = "tmp/system";	// in pkg's memory layer, as DOWNLOADS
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
std::string installed_manifest_directory(std::string_view name);

// The target of the link at path (from the root, as etc/links.conf has
// it); nullopt if path is no link
std::optional<std::string> link_target(std::string_view path);
// A link at path for target in fs::LINKS_FILE (etc/links.conf), fs made to
// read it again; false, and the file as it was, if it can't be written or
// fs refuses it (something is at path)
bool add_link(std::string_view path, std::string_view target);
// The link at path taken out of fs::LINKS_FILE; false if it can't be written
bool remove_link(std::string_view path);

// The directories etc/libpaths lists, in order
std::vector<std::string> library_path_lines();
// directory added to etc/libpaths (at its end) unless it is there; false
// if the file can't be written
bool add_library_directory(std::string_view directory);
// directory's lines taken out of etc/libpaths
bool remove_library_directory(std::string_view directory);

} // namespace pkg::layout
