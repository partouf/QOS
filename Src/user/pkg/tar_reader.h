#pragma once

// A tar archive read as it arrives (from gzip, archive.cpp), a piece at a
// time: ustar headers, with long names from pax ('x') or GNU ('L')
// headers. Packages hold only regular files and directories; anything
// else (links, devices) stops the reading. Every header's checksum is
// checked. Pure.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace pkg {

// What the reader hands each entry to; false from any of them stops it
class TarSink {
public:
	virtual ~TarSink() = default;
	virtual bool begin_file(std::string_view path, std::uint64_t size) = 0;
	virtual bool file_data(std::span<const std::byte> bytes) = 0;
	virtual bool end_file() = 0;
	virtual bool directory(std::string_view path) = 0;
};

class TarReader {
public:
	explicit TarReader(TarSink &sink);

	// The next bytes of the archive; false once it failed (error() says why)
	bool add(std::span<const std::byte> bytes);
	// Whether the archive's end (two empty blocks) was read
	bool is_complete() const { return state_ == State::END; }
	const std::string &error() const { return error_; }

private:
	enum class State : std::uint8_t {
		HEADER,
		FILE_DATA,
		LONG_NAME,	// a pax header's records or a GNU long name
		PADDING,
		END,
		FAILED,
	};

	bool header_complete();
	bool long_name_complete();
	bool fail(std::string why);

	TarSink &sink_;
	State state_ = State::HEADER;
	std::string block_;		// a header as it arrives
	std::string long_text_;		// a pax or GNU long name entry's data as it arrives
	char long_kind_ = 0;		// 'x' or 'L'
	std::string next_path_;		// from the last pax/GNU header, for the next entry
	std::uint64_t left_ = 0;	// bytes of the entry's data still to come
	std::uint64_t padding_ = 0;	// bytes up to the next block
	std::uint32_t empty_blocks_ = 0;
	std::string error_;
};

} // namespace pkg
