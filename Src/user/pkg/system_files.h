#pragma once

// A package's system files on the QOS volume (bin/, sbin/, lib/, etc/:
// SystemPlace::QOS_VOLUME), installed and removed by sbin/update's daemon,
// which checks each against the package's signed manifest (the request
// "package-file" or "package-remove" on the local socket "update",
// Src/user/update/protocol.h; Docs/Packages.md). Only from clearances 0 to 3:
// sudo pkg.

#include "cache.h"

#include <expected>
#include <string>
#include <string_view>

namespace pkg::system_files {

// The file at source (in pkg's /tmp) installed as target
std::expected<void, std::string> install(std::string_view target, std::string_view source, const SignedManifest &manifest);

// The package's file target removed (nothing there: done)
std::expected<void, std::string> remove(std::string_view target, const SignedManifest &manifest);

} // namespace pkg::system_files
