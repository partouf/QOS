// C memory functions (declared in qos/memory.h)
//
// Plain loops: with -ffreestanding / -fno-builtin g++ doesn't turn them
// into calls to memcpy/memset (which here would call themselves).
#include "qos/memory.h"

#include <cstddef>
#include <cstdint>

#if defined(__x86_64__)

namespace qos::memory_functions::detail {

constexpr std::size_t WORD = sizeof(std::uint64_t);

// Up to here a loop of words: "rep" takes longer to get going than such a copy
constexpr std::size_t SMALL = 128;

// (the builtin: a mov, not a call)
template <typename Word = std::uint64_t>
Word word_at(const std::uint8_t *const from)
{
	Word word;
	__builtin_memcpy(&word, from, sizeof(word));
	return word;
}

template <typename Word>
void put_word(std::uint8_t *const to, const Word word)
{
	__builtin_memcpy(to, &word, sizeof(word));
}

} // namespace qos::memory_functions::detail

using namespace qos::memory_functions::detail;

extern "C" {

// noipa: drivers copy from and to memory a device uses too, so the compiler
// may not move a copy or leave one out, whatever it sees that it does.
// 4 bytes are read and written at once.
//
// Also right when the two overlap and dst is before src: memmove's.
[[gnu::noipa]] void *memcpy(void *dst, const void *src, std::size_t n)
{
	auto *to = static_cast<std::uint8_t *>(dst);
	auto *from = static_cast<const std::uint8_t *>(src);
	if (n < WORD) {
		if (n >= 4) {
			const auto first_half = word_at<std::uint32_t>(from);
			const auto last_half = word_at<std::uint32_t>(from + n - 4);
			put_word(to, first_half);
			put_word(to + n - 4, last_half);
			return dst;
		}
		for (; n > 0; --n) {
			*to++ = *from++;
		}
		return dst;
	}
	// whole words, then the last 8 bytes, over some of those again
	auto *const last = to + n - WORD;
	const auto last_word = word_at(from + n - WORD);
	if (n <= SMALL) {
		for (; to < last; to += WORD, from += WORD) {
			put_word(to, word_at(from));
		}
	} else {
		auto words = n / WORD;
		asm volatile("rep movsq" : "+D"(to), "+S"(from), "+c"(words) : : "memory");
	}
	put_word(last, last_word);
	return dst;
}

[[gnu::noipa]] void *memset(void *dst, const int value, std::size_t n)
{
	auto *to = static_cast<std::uint8_t *>(dst);
	const auto word = static_cast<std::uint8_t>(value) * 0x0101010101010101u;
	if (n < WORD) {
		for (; n > 0; --n) {
			*to++ = static_cast<std::uint8_t>(value);
		}
		return dst;
	}
	auto *const last = to + n - WORD;
	if (n <= SMALL) {
		for (; to < last; to += WORD) {
			put_word(to, word);
		}
	} else {
		auto words = n / WORD;
		asm volatile("rep stosq" : "+D"(to), "+c"(words) : "a"(word) : "memory");
	}
	put_word(last, word);
	return dst;
}

} // extern "C"

#else

extern "C" {

void *memcpy(void *dst, const void *src, std::size_t n)
{
	// words, then the bytes left (DF is clear: the entry code sees to it)
	auto *to = dst;
	auto words = n / 4;
	asm volatile("rep movsd" : "+D"(to), "+S"(src), "+c"(words) : : "memory");
	auto bytes = n % 4;
	asm volatile("rep movsb" : "+D"(to), "+S"(src), "+c"(bytes) : : "memory");
	return dst;
}

void *memset(void *dst, const int value, std::size_t n)
{
	const auto word = static_cast<std::uint8_t>(value) * 0x01010101u;
	auto *to = dst;
	auto words = n / 4;
	asm volatile("rep stosd" : "+D"(to), "+c"(words) : "a"(word) : "memory");
	auto bytes = n % 4;
	asm volatile("rep stosb" : "+D"(to), "+c"(bytes) : "a"(word) : "memory");
	return dst;
}

} // extern "C"

#endif

extern "C" {

void *memmove(void *dst, const void *src, std::size_t n)
{
	auto *d = static_cast<std::uint8_t *>(dst);
	auto *s = static_cast<const std::uint8_t *>(src);
	if (d <= s || d >= s + n) {
		return memcpy(dst, src, n);
	}
	// overlapping with dst after src: copy backwards
#if defined(__x86_64__)
	for (; n >= WORD; n -= WORD) {
		put_word(d + n - WORD, word_at(s + n - WORD));
	}
#endif
	for (; n > 0; --n) {
		d[n - 1] = s[n - 1];
	}
	return dst;
}

int memcmp(const void *a, const void *b, std::size_t n)
{
	auto *pa = static_cast<const std::uint8_t *>(a);
	auto *pb = static_cast<const std::uint8_t *>(b);
#if defined(__x86_64__)
	// the words that are the same; the bytes then tell which is less
	for (; n >= WORD && word_at(pa) == word_at(pb); n -= WORD) {
		pa += WORD;
		pb += WORD;
	}
#endif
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
