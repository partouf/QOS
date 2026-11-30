// C memory functions (declared in qos/memory.h)
//
// Plain loops: with -ffreestanding / -fno-builtin g++ doesn't turn them
// into calls to memcpy/memset (which here would call themselves).
#include "qos/memory.h"

#include <cstddef>
#include <cstdint>

extern "C" {

void *memcpy(void *dst, const void *src, std::size_t n)
{
	auto *d = static_cast<std::uint8_t *>(dst);
	auto *s = static_cast<const std::uint8_t *>(src);
	for (; n > 0; --n) {
		*d++ = *s++;
	}
	return dst;
}

void *memmove(void *dst, const void *src, std::size_t n)
{
	auto *d = static_cast<std::uint8_t *>(dst);
	auto *s = static_cast<const std::uint8_t *>(src);
	if (d <= s || d >= s + n) {
		return memcpy(dst, src, n);
	}
	// overlapping with dst after src: copy backwards
	for (; n > 0; --n) {
		d[n - 1] = s[n - 1];
	}
	return dst;
}

void *memset(void *dst, const int value, std::size_t n)
{
	auto *d = static_cast<std::uint8_t *>(dst);
	for (; n > 0; --n) {
		*d++ = static_cast<std::uint8_t>(value);
	}
	return dst;
}

int memcmp(const void *a, const void *b, std::size_t n)
{
	auto *pa = static_cast<const std::uint8_t *>(a);
	auto *pb = static_cast<const std::uint8_t *>(b);
	for (; n > 0; --n, ++pa, ++pb) {
		if (*pa != *pb) {
			return *pa < *pb ? -1 : 1;
		}
	}
	return 0;
}

void *memchr(const void *s, const int value, std::size_t n)
{
	auto *p = static_cast<const std::uint8_t *>(s);
	for (; n > 0; --n, ++p) {
		if (*p == static_cast<std::uint8_t>(value)) {
			return const_cast<std::uint8_t *>(p);
		}
	}
	return nullptr;
}

} // extern "C"
