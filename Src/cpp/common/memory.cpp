// C memory functions (declared in qos/memory.h)
//
// memcpy/memmove/memset use rep movsb / rep stosb instead of loops: g++
// may turn such a loop into a call to memcpy/memset, which would then
// call itself.
#include "qos/memory.h"

#include <cstddef>
#include <cstdint>

extern "C" {

void *memcpy(void *dst, const void *src, std::size_t n)
{
	void *d = dst;
	asm volatile("cld\n\trep movsb" : "+D"(d), "+S"(src), "+c"(n) : : "memory");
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
	d += n - 1;
	s += n - 1;
	asm volatile("std\n\trep movsb\n\tcld" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
	return dst;
}

void *memset(void *dst, const int value, std::size_t n)
{
	void *d = dst;
	asm volatile("cld\n\trep stosb" : "+D"(d), "+c"(n) : "a"(value) : "memory");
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
