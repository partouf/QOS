// Signatures on Linux programs' files (Docs/Signing.md), for programs signed
// to have memory writable and executable at once (Node's V8): bin/linux
// itself is signed for it, and gives it up before it runs a program that
// isn't. In such a program every file mapped as code must be signed too.
#pragma once

#include "qos/signed_file.h"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace linux_layer::signatures {

// A validly signed file, read with its blocks checked. The descriptor stays the caller's.
class SignedFile {
public:
	// nullopt: not signed, or not with a key of etc/trusted_keys
	static std::optional<SignedFile> open(int descriptor);

	std::uint32_t size() const { return trailer_.content_size; }	// without the signature
	bool may_write_code() const { return (trailer_.permissions & qos::signed_file::WRITABLE_CODE) != 0; }
	// into.size() bytes from offset; false if they aren't all there as they were signed
	bool read(std::uint64_t offset, std::span<char> into) const;

private:
	SignedFile(int descriptor, const qos::signed_file::Trailer &trailer, std::vector<std::uint8_t> table);

	int descriptor_;
	qos::signed_file::Trailer trailer_;
	std::vector<std::uint8_t> table_;
};

} // namespace linux_layer::signatures
