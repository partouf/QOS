#pragma once

// Signatures on what runs with the system's privileges (QKernel,
// Src/cpp/kernel/loading/signatures.cpp; Docs/Signing.md): every module,
// and every program (with its libraries) that runs with clearance 0, 1 or 2,
// must be signed with a trusted key (the format: qos/signed_file.h).
//
//   - Trusted keys: etc/trusted_keys, which stage 2 loads with pci, ata
//     and fs (only if it is of clearance 0) and hands over in BootInfo; read
//     once by init(), before the first module, into a table on the heap.
//   - A release image (QKernel built with QOS_RELEASE=1: -DQOS_RELEASE)
//     trusts only the key file's release keys and refuses what isn't
//     signed by one; a development image (any other build) trusts its
//     development keys too and uses what isn't validly signed after a
//     warning line.
//   - Modules are checked here, in memory (check_image); programs and
//     libraries a block at a time as they are read
//     (programs/detail/signed_files.h), with the verdict from may_use.
//
// Boot processor only (init at boot, then module installation and program
// loading); the table doesn't change after init.

#include "qos/qos.h"
#include "qos/abi/boot_info.h"
#include "qos/signed_file.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::signatures {

#if defined(QOS_RELEASE)
constexpr bool IS_RELEASE_IMAGE = true;
#else
constexpr bool IS_RELEASE_IMAGE = false;
#endif

constexpr std::string_view KEY_FILE = "etc/trusted_keys";

// The highest clearance whose programs must be signed (::programs::CLEARANCE_DAEMONS)
constexpr std::uint32_t HIGHEST_CHECKED_CLEARANCE = 2;

// Read the trusted keys from the files stage 2 loaded; one boot line
QOS_CALL void init(const BootInfo &boot_info);

// The keys this image trusts (a release image: only the release keys)
QOS_CALL std::span<const signed_file::TrustedKey> trusted_keys();

// Whether a file of path whose check came out so may be used: VALID
// always; anything else only on a development image. Prints why for
// anything but VALID (path: not signed: refused (release image) / used
// anyway (development image)).
QOS_CALL bool may_use(std::string_view path, signed_file::Check check);

// A module's file, in memory as a whole: whether it may be loaded, and
// its content (what to load: the file without its signature). The line
// may_use prints only once (is_reported: false at first, set then).
struct Verdict {
	bool may_load;
	std::span<const char> content;
};
QOS_CALL Verdict check_image(std::string_view path, std::span<const char> image, bool &is_reported);

} // namespace qos::signatures
