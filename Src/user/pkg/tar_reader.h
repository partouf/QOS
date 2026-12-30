#pragma once

// A tar archive read as it arrives (from gzip, archive.cpp), a piece at a
// time: ustar headers, with long names from pax ('x') or GNU ('L')
// headers. QOS's packages hold only regular files and directories, so a
// sink refuses links unless it takes them (Ubuntu's packages have them);
// devices stop the reading. Every header's checksum is checked. Pure.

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
	virtual bool begin_file(std::string_view path, std::uint64_t size, std::uint32_t mode) = 0;
	virtual bool file_data(std::span<const std::byte> bytes) = 0;
	virtual bool end_file() = 0;
	virtual bool directory(std::string_view path) = 0;
	virtual bool symbolic_link(std::string_view, std::string_view /*target*/) { return false; }
	// Another name for a file that came before (its path as in the archive)
	virtual bool hard_link(std::string_view, std::string_view /*file*/) { return false; }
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
		LONG_NAME,	// a pax header's records, a GNU long name or link target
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
	char long_kind_ = 0;		// 'x', 'L' or 'K'
	std::string next_path_;		// from the last pax/GNU header, for the next entry
	std::string next_target_;
	std::uint64_t left_ = 0;	// bytes of the entry's data still to come
	std::uint64_t padding_ = 0;	// bytes up to the next block
	std::uint32_t empty_blocks_ = 0;
	std::string error_;
};

} // namespace pkg
