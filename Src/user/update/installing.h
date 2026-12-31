// Installing a module or QKernel, if its signature is valid, and a
// package's files on the QOS volume, if its manifest's is (installing.cpp;
// Docs/Signing.md, Docs/Packages.md)
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace update::installing {

// The trusted keys, as for QKernel
constexpr std::string_view KEY_FILE = "etc/trusted_keys";
// Where a module is written before it is renamed into mods/ (mods/ may
// have no room for another name)
constexpr std::string_view NEW_FILE = "etc/update.new";

// The target that replaces QKernel (fs::replace_kernel): with the file's
// content, its signature left off
constexpr std::string_view KERNEL_TARGET = "QKernel";

// lib/net-NAME: every network driver, enabled (also in mods/) or not
// (Docs/HardwareSupport.md)
constexpr std::string_view NETWORK_DRIVERS = "lib/net-";

// Install file as target (mods/NAME, or KERNEL_TARGET) if it is validly
// signed with a key of KEY_FILE (only while that is of clearance 0; its
// development keys only when it lists any); the line to answer
// (protocol.h)
std::string install(std::string_view target, std::span<const std::uint8_t> file);

// A package's system file on the QOS volume (Docs/Packages.md): target
// (bin/, sbin/, lib/, etc/ or mods/ and a name, or KERNEL_TARGET, pkg::system_place_of) installed
// as file if manifest, signed (signature: its manifest.sig) with a key of
// KEY_FILE, lists target as a system file of this size and SHA-256, and
// marked executable if it says so. A network driver (lib/net-NAME) that is
// enabled is brought up to date in mods/ as well. A module or QKernel must be validly
// signed itself as well (install). The file is of clearance 1 (update's)
// afterwards. Only for callers of clearances 0 to 3 (sudo pkg): the line to
// answer
std::string install_package_file(std::string_view target, std::span<const std::uint8_t> file, std::string_view manifest,
	std::string_view signature, std::uint32_t caller_clearance);

// The package's system file target removed, if manifest (signed as above)
// lists it and the file there is the one it lists (size and SHA-256); a
// target that isn't there is removed already. Clearances 0 to 3: the line to
// answer
std::string remove_package_file(std::string_view target, std::string_view manifest, std::string_view signature,
	std::uint32_t caller_clearance);

// The network driver target (mods/NAME) removed, if its file is in lib/
// (NETWORK_DRIVERS), from where it can be put back. Clearances 0 to 3: the
// line to answer
std::string remove_network_driver(std::string_view target, std::uint32_t caller_clearance);

} // namespace update::installing
