#pragma once

// Ubuntu's InRelease (dists/SUITE/InRelease): the SHA-256 of every package
// list, signed by Ubuntu (OpenPGP, clear-signed). Only what the signature
// covers is used.

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace pkg::ubuntu {

struct ListedFile {
	std::uint64_t size;
	std::string sha256;
};

class ReleaseFile {
public:
	// Checked against Ubuntu's archive key (archive_key.h); why not otherwise
	static std::expected<ReleaseFile, std::string> verified(std::string_view in_release);

	std::string_view suite() const;
	// When it was made, seconds since 1970; an older one than was seen
	// before is an old state of the archive sent again
	std::optional<std::int64_t> made_at() const;
	// The entry of path ("main/binary-amd64/Packages.xz")
	std::optional<ListedFile> file(std::string_view path) const;

private:
	explicit ReleaseFile(std::string text);

	std::string text_;
};

} // namespace pkg::ubuntu
