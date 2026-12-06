#pragma once

// Formatted output for user programs: qos::runtime::print and println format
// with {fmt} (qos/runtime/format.h; the format string is checked at compile time,
// as with fmt::print) and write the text to a stream (qos/runtime/stream.h), out()
// unless another is given.
//
//   qos::runtime::print("{} bytes\n", size);                  // to out()
//   qos::runtime::println(qos::runtime::stream::err(), "no file {}", path);
//   qos::runtime::stream::File log{"etc/log.txt"sv, qos::runtime::stream::File::Mode::APPEND};
//   qos::runtime::print(log, "run {}\n", runs);               // to the file
//
// Kept apart from qos/runtime/stream.h so that programs (and runtime files) that
// only use streams don't compile {fmt}, which also brings the C library's
// <cstring> along.

#include "qos/runtime/format.h"
#include "qos/runtime/stream.h"

#include <span>
#include <string_view>
#include <type_traits>

namespace qos::runtime {

namespace print_detail {

// A C string (char * or const char *) becomes a std::string_view: with
// FMT_BUILTIN_TYPES 0 (qos/runtime/format.h), {fmt} refuses char pointers ("formatting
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

// The same, followed by '\n', in one write: on an unbuffered stream (err())
// the line stays whole even when other programs print at the same time
template <typename... T>
void println(stream::Stream &stream, const fmt::format_string<print_detail::Argument<T>...> format, T &&...arguments)
{
	fmt::memory_buffer text;
	fmt::vformat_to(fmt::appender(text), format.str,
		fmt::make_format_args(print_detail::lvalue(print_detail::argument(static_cast<T &&>(arguments)))...));
	text.push_back('\n');
	stream.write(std::span<const char>{text.data(), text.size()});
}

template <typename... T>
void println(const fmt::format_string<print_detail::Argument<T>...> format, T &&...arguments)
{
	println(stream::out(), format, static_cast<T &&>(arguments)...);
}

} // namespace qos::runtime
