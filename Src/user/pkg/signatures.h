#pragma once

// A manifest's signature (manifest.sig): QOS's own (Docs/Signing.md),
// made by tools/qossign over manifest.json, so it is the block table and
// trailer qossign appends, without the content. Checked as QKernel and
// sbin/update check a signed file (qos/signed_file.h, Monocypher), against
// etc/trusted_keys (only while that is of clearance 0): release keys always,
// development keys only when the key file lists one.

#include <expected>
#include <string>
#include <string_view>

namespace pkg::signatures {

// Whether signature is a valid one of manifest; why not otherwise
std::expected<void, std::string> check(std::string_view manifest, std::string_view signature);

} // namespace pkg::signatures
