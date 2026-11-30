#pragma once

// Streams for user programs: what a C FILE is (a handle plus a buffer in
// the program), without POSIX. The implementation is in the runtime
// (Src/user/runtime/stream.cpp).
//
//   qos::print("{} bytes\n", size);                  // to out()
//   qos::stream::File log{"etc/log.txt"sv, qos::stream::File::Mode::APPEND};
//   qos::print(log, "run {}\n", runs);               // to the file
//   qos::stream::out().write("text"sv);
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

#include "qos/format.h"

#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>

namespace qos::stream {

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

} // namespace qos::stream

namespace qos {

namespace print_detail {

// A C string (char * or const char *) becomes a std::string_view: with
// FMT_BUILTIN_TYPES 0 (qos/format.h), {fmt} refuses char pointers ("formatting
// of non-void pointers is disallowed"); string literals and everything else
// pass as they are
template <typename T>
inline constexpr bool C_STRING = std::is_same_v<std::remove_cvref_t<T>, const char *>
	|| std::is_same_v<std::remove_cvref_t<T>, char *>;

template <typename T>
using Argument = std::conditional_t<C_STRING<T>, std::string_view, T>;

template <typename T>
decltype(auto) argument(T &&value)
{
	if constexpr (C_STRING<T>) {
		return std::string_view{value};
	} else {
		return static_cast<T &&>(value);
	}
}

// make_format_args takes lvalues; the temporaries live until the end of
// the full expression they are made in
template <typename T>
T &lvalue(T &&value)
{
	return static_cast<T &>(value);	// "return value" would be an xvalue (C++23)
}

} // namespace print_detail

// Format with {fmt} (compile-time checked format string, as fmt::print)
// and write the text to stream / to out()
template <typename... T>
void print(stream::Stream &stream, const fmt::format_string<print_detail::Argument<T>...> format, T &&...arguments)
{
	fmt::memory_buffer text;	// 500 bytes here; longer texts grow on the heap
	fmt::vformat_to(fmt::appender(text), format.str,
		fmt::make_format_args(print_detail::lvalue(print_detail::argument(static_cast<T &&>(arguments)))...));
	stream.write(std::span<const char>{text.data(), text.size()});
}

template <typename... T>
void print(const fmt::format_string<print_detail::Argument<T>...> format, T &&...arguments)
{
	print(stream::out(), format, static_cast<T &&>(arguments)...);
}

// The same, followed by '\n'
template <typename... T>
void println(stream::Stream &stream, const fmt::format_string<print_detail::Argument<T>...> format, T &&...arguments)
{
	print(stream, format, static_cast<T &&>(arguments)...);
	stream.write(std::string_view{"\n"});
}

template <typename... T>
void println(const fmt::format_string<print_detail::Argument<T>...> format, T &&...arguments)
{
	println(stream::out(), format, static_cast<T &&>(arguments)...);
}

} // namespace qos
