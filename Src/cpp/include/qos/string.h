#pragma once

// String functions.
//
// qos::strlen and qos::strnlen are the ones to use: constexpr, so they also
// work at compile time (static_assert(qos::strlen("abc") == 3)). strnlen is
// for fixed-size fields that are only zero terminated when the text is
// shorter (file names in qos/storage/fs.h, qos::BootFile). The C function ::strlen
// exists only because g++ and the freestanding headers call it by that
// name (std::string_view from a const char *, for example); it forwards to
// qos::strlen (Src/cpp/common/string.cpp).

#include "qos/qos.h"

#include <cstddef>

namespace qos {

constexpr std::size_t strlen(const char *s)
{
	std::size_t length = 0;
	while (s[length] != '\0') {
		++length;
	}
	return length;
}

// Length of s, but at most max: stops at a terminator or after max bytes
constexpr std::size_t strnlen(const char *s, const std::size_t max)
{
	std::size_t length = 0;
	while (length < max && s[length] != '\0') {
		++length;
	}
	return length;
}

static_assert(strlen("") == 0);
static_assert(strlen("hello") == 5);
static_assert(strnlen("hello", 3) == 3);
static_assert(strnlen("hi\0xyz", 6) == 2);

} // namespace qos

extern "C" QOS_EXPORT __attribute__((externally_visible)) std::size_t strlen(const char *s);	// see qos/memory.h
