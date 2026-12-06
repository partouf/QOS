#pragma once

// {fmt} for user programs (third_party/fmt, header-only), configured for
// QOS. Programs include this header, never <fmt/...> directly, so every
// part of a program sees the same configuration:
//
//   - FMT_HEADER_ONLY: nothing to link
//   - FMT_USE_LOCALE 0: no std::locale (it lives in libstdc++'s compiled
//     library, which programs don't link)
//   - FMT_THROW: no exception objects (std::runtime_error, std::bad_alloc
//     aren't there either); an error goes straight to fmt::assert_fail
//   - FMT_CUSTOM_ASSERT_FAIL: QOS's own fmt::assert_fail (in the runtime,
//     Src/user/runtime/fmt_support.cpp) prints "fmt: <message>" and ends
//     the program with ERROR, instead of fprintf(stderr) and abort()
//   - FMT_BUILTIN_TYPES 0 and FMT_OPTIMIZE_SIZE 2: only what a program
//     formats is compiled in; floating-point formatting (about 22KB) only
//     comes along in programs that format a float or double. Without them
//     a program that uses {fmt} grows by about 45KB, with them by about
//     8.5KB (a QOS file can be at most 64KB).
//
// With FMT_BUILTIN_TYPES 0, {fmt} refuses a C string that isn't a literal
// (a char * or const char * variable: "formatting of non-void pointers is
// disallowed"); qos::runtime::print turns those into std::string_view itself, with
// fmt::format_to pass std::string_view{text}.
//
// Formatting into a buffer (fmt::format_to, fmt::format_to_n) works as in
// {fmt}. fmt::print does not: it writes to a C FILE (stdout); QOS programs
// print with qos::runtime::print (qos/runtime/print.h).
//
// User programs only (compiled hosted, with third_party/fmt/include on the
// include path, see compile.sh).

#define FMT_HEADER_ONLY
#define FMT_USE_LOCALE 0
#define FMT_BUILTIN_TYPES 0
#define FMT_OPTIMIZE_SIZE 2
#define FMT_CUSTOM_ASSERT_FAIL
#define FMT_THROW(x) ::fmt::assert_fail(__FILE__, __LINE__, #x)

#include <fmt/format.h>
