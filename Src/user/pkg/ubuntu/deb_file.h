#pragma once

// A .deb file read as it arrives: an ar archive of debian-binary, the
// control archive (control, scripts, conffiles) and the data archive (the
// files, from the root), both tar, compressed. Each goes through its own
// TarSink, control first.

#include "../tar_reader.h"
#include "decompressor.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace pkg::ubuntu {

class DebFile {
public:
	DebFile(TarSink &control, TarSink &data);
	~DebFile();

	// The next bytes of the file; false once it failed (error() says why)
	bool add(std::span<const std::byte> bytes);
	// Whether both archives came to their end
	bool is_complete() const { return has_control_ && has_data_ && error_.empty(); }
	const std::string &error() const { return error_; }

private:
	enum class State : std::uint8_t {
		START,		// the ar archive's first line
		HEADER,		// a member's header
		MEMBER,
		PADDING,	// members begin at even places
	};

	bool begin_member();
	bool end_member();
	bool fail(std::string why);

	TarSink &control_;
	TarSink &data_;
	State state_ = State::START;
	std::string gathered_;		// the first line, a header, as they arrive
	std::string member_;
	std::uint64_t left_ = 0;	// of the member
	bool is_padded_ = false;
	std::unique_ptr<TarReader> tar_;
	std::unique_ptr<Decompressor> decompressor_;
	bool has_control_ = false;
	bool has_data_ = false;
	std::string error_;
};

} // namespace pkg::ubuntu
