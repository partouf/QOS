#pragma once

// Streams for user programs: what a C FILE is (a handle plus a buffer in
// the program), without POSIX. The implementation is in the runtime
// (Src/user/runtime/stream.cpp).
//
//   qos::user::stream::out().write("text"sv);
//   qos::user::stream::File log{"etc/log.txt"sv, qos::user::stream::File::Mode::APPEND};
//   log.write("run 7\n"sv);
//
// Formatted output, qos::user::print("{} bytes\n", size), is in qos/user/print.h (with
// {fmt}); this header doesn't need {fmt}.
//
// A Stream buffers in the program's own memory and hands whole pieces to
// its write_out()/read_in(), which subclasses define (like the function
// pointers in a C FILE). What is behind it:
//
//   - File: a file, straight through the module fs (fs::read, fs::write:
//     stateless, so the File keeps a copy of the path and its own offset;
//     no handle anywhere else)
//   - out(), err(), in(): the program's standard streams (channels 1, 2
//     and 0). For now out() and err() print with DEBUG_PRINT and in()
//     reads nothing; later they go through the module channels, so whoever
//     starts the program decides where they lead.
//
// Buffering: out() by line (flushed at every '\n'), err() not at all, a
// File by BUFFER_SIZE bytes; flush() hands over what is buffered. The
// standard streams are flushed when the program exits (main returns or
// qos::user::exit), a File when it goes out of scope.
//
// Errors: a short write sets failed() and stays set; what didn't fit is
// dropped, nothing is retried.

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::user::stream {

class Stream {
public:
	static constexpr std::uint32_t BUFFER_SIZE = 256;

	enum class Buffering : std::uint8_t {
		LINE,	// flush at every '\n'
		FULL,	// flush when the buffer is full
		NONE,	// every write goes straight to write_out
	};

	Stream(const Stream &) = delete;
	Stream &operator=(const Stream &) = delete;

	// Hand data to the stream (buffered); the bytes taken: all of them,
	// unless the stream fails
	std::uint32_t write(std::span<const char> data);
	std::uint32_t write(const std::string_view text) { return write(std::span<const char>{text.data(), text.size()}); }

	// Read up to data.size() bytes (unbuffered: anything written is
	// flushed first); 0 at the end
	std::uint32_t read(std::span<char> data);

	// Hand over everything buffered; false if not all of it was taken
	bool flush();

	bool failed() const { return failed_; }

protected:
	constexpr explicit Stream(const Buffering buffering) : buffering_{buffering} {}
	~Stream() = default;	// not deleted through Stream

	// Where the bytes go / come from: how many were written / read
	virtual std::uint32_t write_out(std::span<const char> data) = 0;
	virtual std::uint32_t read_in(std::span<char> data) = 0;

	// Bytes in the buffer, not yet handed to write_out
	std::uint32_t buffered() const { return used_; }

private:
	char buffer_[BUFFER_SIZE] = {};
	std::uint32_t used_ = 0;
	Buffering buffering_;
	bool failed_ = false;
};

// A file, read and written through the module fs. It must exist (fs can't
// create files yet), and it can only grow up to the end of its sectors
// (fs::write).
class File final : public Stream {
public:
	enum class Mode : std::uint8_t {
		READ,		// from the start; writing fails
		APPEND,		// writes go to the end
		OVERWRITE,	// from the start, over what is there (the size
				// doesn't shrink: fs can't truncate yet)
	};
	static constexpr std::uint32_t MAX_PATH = 64;

	File(std::string_view path, Mode mode);
	~File() { flush(); }

	// Whether the file exists (and the path fits)
	bool is_open() const { return open_; }
	// Where the next byte is read or written
	std::uint32_t position() const { return offset_ + buffered(); }

private:
	std::uint32_t write_out(std::span<const char> data) override;
	std::uint32_t read_in(std::span<char> data) override;

	char path_[MAX_PATH];
	std::uint32_t path_length_ = 0;
	std::uint32_t offset_ = 0;
	Mode mode_;
	bool open_ = false;
};

// A standard stream: channel 0 (in), 1 (out) or 2 (err)
class Standard final : public Stream {
public:
	constexpr Standard(const std::uint32_t channel, const Buffering buffering)
		: Stream{buffering}, channel_{channel} {}

	std::uint32_t channel() const { return channel_; }

private:
	std::uint32_t write_out(std::span<const char> data) override;
	std::uint32_t read_in(std::span<char> data) override;

	std::uint32_t channel_;
};

Standard &in();
Standard &out();
Standard &err();

} // namespace qos::user::stream
