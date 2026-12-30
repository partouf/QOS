#pragma once

// A compressed stream unpacked as it arrives, a piece at a time: xz
// (liblzma), zstd (libzstd) and gzip (zlib), told apart by their first
// bytes. What Ubuntu's package lists and .deb files come in.

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string>

namespace pkg::ubuntu {

// Takes the next unpacked bytes; false stops it
using ByteSink = std::function<bool(std::span<const std::byte>)>;

class Decompressor {
public:
	explicit Decompressor(ByteSink sink);
	~Decompressor();
	Decompressor(const Decompressor &) = delete;
	Decompressor &operator=(const Decompressor &) = delete;

	// The next compressed bytes; false once it failed (error() says why;
	// empty: the sink stopped it)
	bool add(std::span<const std::byte> bytes);
	// Whether the stream came to its end
	bool is_complete() const;
	const std::string &error() const { return error_; }

	class Format;	// one compression's state (decompressor.cpp)

private:
	ByteSink sink_;
	std::string start_;	// the first bytes, until they tell the format
	std::unique_ptr<Format> format_;
	std::string error_;
};

} // namespace pkg::ubuntu
