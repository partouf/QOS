// The C memory functions of QKernel and the modules (Src/cpp/common/memory.cpp,
// 64-bit), under other names, against plain loops: every size around where
// they change their way, alignments, overlaps, and nothing written beside
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#define memcpy qos_memcpy
#define memmove qos_memmove
#define memset qos_memset
#define memcmp qos_memcmp
#define memchr qos_memchr
#include "../../Src/cpp/common/memory.cpp"
#undef memcpy
#undef memmove
#undef memset
#undef memcmp
#undef memchr

namespace {

int checks = 0;
int failures = 0;

void check(const bool passed, const char *const what)
{
	++checks;
	if (!passed) {
		++failures;
		std::printf("FAILED: %s\n", what);
	}
}

using Bytes = std::vector<std::uint8_t>;
constexpr std::size_t ROOM = 700;

Bytes numbered(const std::uint32_t seed)
{
	Bytes bytes(ROOM);
	for (std::size_t i = 0; i < ROOM; ++i) {
		bytes[i] = static_cast<std::uint8_t>((i + seed) * 167 >> 3);
	}
	return bytes;
}

int sign(const int value)
{
	return (value > 0) - (value < 0);
}

} // namespace

int main()
{
	bool are_copied = true;
	bool are_moved = true;
	bool are_set = true;
	bool are_compared = true;
	for (std::size_t size = 0; size <= 300; ++size) {
		for (std::size_t to = 0; to < 9; ++to) {
			for (std::size_t from = 0; from < 9; ++from) {
				const auto source = numbered(1);
				auto got = numbered(77);
				auto right = got;
				for (std::size_t i = 0; i < size; ++i) {
					right[to + i] = source[from + i];
				}
				are_copied = are_copied && qos_memcpy(got.data() + to, source.data() + from, size) == got.data() + to && got == right;
			}
			auto got = numbered(5);
			auto right = got;
			std::fill_n(right.begin() + static_cast<std::ptrdiff_t>(to), size, std::uint8_t{0xA7});
			are_set = are_set && qos_memset(got.data() + to, 0x12A7, size) == got.data() + to && got == right;
		}
		for (const std::size_t apart : {0, 1, 3, 7, 8, 9, 15, 16, 40, 128, 200}) {
			for (const bool is_up : {false, true}) {
				auto got = numbered(9);
				const auto before = got;
				auto right = got;
				const auto to = is_up ? 3 + apart : 3;
				const auto from = is_up ? 3 : 3 + apart;
				for (std::size_t i = 0; i < size; ++i) {
					right[to + i] = before[from + i];
				}
				qos_memmove(got.data() + to, got.data() + from, size);
				are_moved = are_moved && got == right;
			}
		}
		const auto one = numbered(3);
		are_compared = are_compared && qos_memcmp(one.data() + 1, numbered(3).data() + 1, size) == 0;
		for (std::size_t at = 0; at < size; at += 1 + size / 40) {
			auto other = one;
			other[1 + at] = static_cast<std::uint8_t>(other[1 + at] ^ 0x81);
			if (at + 1 < size) {
				other[2 + at] = static_cast<std::uint8_t>(~other[2 + at]);	// (what comes after doesn't count)
			}
			are_compared = are_compared
				&& sign(qos_memcmp(one.data() + 1, other.data() + 1, size)) == (one[1 + at] < other[1 + at] ? -1 : 1);
		}
	}
	check(are_copied, "memcpy");
	check(are_moved, "memmove");
	check(are_set, "memset");
	check(are_compared, "memcmp");
	std::printf("memory: %d checks, %d failed\n", checks, failures);
	return failures;
}
