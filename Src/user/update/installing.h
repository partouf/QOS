// Installing a module or QKernel, if its signature is valid (installing.cpp;
// Docs/Signing.md)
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

// Install file as target (mods/NAME, or KERNEL_TARGET) if it is validly
// signed with a key of KEY_FILE (only while that is of group 0; its
// development keys only when it lists any); the line to answer
// (protocol.h)
std::string install(std::string_view target, std::span<const std::uint8_t> file);

} // namespace update::installing
