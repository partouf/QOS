// Host test of QOS's malloc (third_party/picolibc/libc/stdlib/qos-malloc.c,
// tools/tests/run.sh) on a fake sbrk: a random mix of malloc, calloc,
// realloc, memalign and free, every block filled with its own pattern and
// compared before it is freed or moved, the heap walked now and then
// (malloc_test_check: flags, sizes, lists, no free neighbours)
#include "malloc_test.h"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

namespace {

int checks = 0;
int failed = 0;

void check(const bool ok, const char *what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}

// The fake heap: sbrk hands out the arena in order; gap_next leaves a gap
// before the next piece, as another user of sbrk would
constexpr std::size_t ARENA = 256u << 20;
alignas(16) unsigned char arena[ARENA];
std::size_t brk = 0;
std::size_t gap_next = 0;
std::size_t first_block = 0;
std::vector<void *> regions;

long heap_check()
{
	return malloc_test_check(regions.data(), regions.size());
}

struct Live {
	unsigned char *p;
	std::size_t n;
	unsigned char pattern;
};

bool holds(const Live &live)
{
	for (std::size_t i = 0; i < live.n; ++i) {
		if (live.p[i] != static_cast<unsigned char>(live.pattern + i)) {
			return false;
		}
	}
	return true;
}

void fill(Live &live, const unsigned char pattern)
{
	live.pattern = pattern;
	for (std::size_t i = 0; i < live.n; ++i) {
		live.p[i] = static_cast<unsigned char>(pattern + i);
	}
}

void test_basics()
{
	void *p = test_malloc(1);
	first_block = static_cast<std::size_t>(static_cast<unsigned char *>(p) - arena) - 16;
	regions.push_back(arena + first_block);
	check(p != nullptr && reinterpret_cast<std::uintptr_t>(p) % 16 == 0, "malloc(1): 16-byte aligned");
	check(test_malloc_usable_size(p) >= 1, "usable size at least asked");
	test_free(p);
	check(heap_check() == 1, "after free: one free block");
	errno = 0;
	check(test_malloc(SIZE_MAX - 8) == nullptr && errno == ENOMEM, "too large: ENOMEM");
	check(test_calloc(SIZE_MAX / 2, 4) == nullptr && errno == ENOMEM, "calloc overflow: ENOMEM");
	auto *zero = static_cast<unsigned char *>(test_calloc(1000, 3));
	bool all_zero = zero != nullptr;
	for (std::size_t i = 0; all_zero && i < 3000; ++i) {
		all_zero = zero[i] == 0;
	}
	check(all_zero, "calloc: zeroed");
	std::memset(zero, 0xAB, 3000);
	test_free(zero);
	zero = static_cast<unsigned char *>(test_calloc(3000, 1));
	all_zero = zero != nullptr;
	for (std::size_t i = 0; all_zero && i < 3000; ++i) {
		all_zero = zero[i] == 0;
	}
	check(all_zero, "calloc of reused memory: zeroed");
	test_free(zero);
	void *aligned = nullptr;
	check(test_posix_memalign(&aligned, 4096, 100) == 0 && reinterpret_cast<std::uintptr_t>(aligned) % 4096 == 0,
		"posix_memalign 4096");
	check(test_posix_memalign(&aligned, 3, 100) == EINVAL, "posix_memalign: not a power of two");
	test_free(aligned);
	void *from_null = test_realloc(nullptr, 10);
	check(from_null != nullptr, "realloc(NULL): malloc");
	auto *grown = static_cast<unsigned char *>(test_realloc(from_null, 100));
	check(grown == from_null, "realloc: grown in place into the free block after it");
	test_free(grown);
	check(heap_check() == 1, "after basics: all free, one block");
	// sbrk's next piece away from the heap's end: a region of its own
	gap_next = 4096;
	const auto region_start = brk + gap_next;
	void *beyond = test_malloc(1u << 20);
	regions.push_back(arena + region_start);
	check(beyond != nullptr && heap_check() >= 0, "a region apart from the first");
	test_free(beyond);
}

void test_random(const unsigned seed)
{
	std::mt19937 random{seed};
	std::vector<Live> lives;
	bool intact = true;
	bool aligned = true;
	bool consistent = true;
	for (int step = 0; step < 40000; ++step) {
		const auto choice = random() % 100;
		if (choice < 45 || lives.empty()) {
			// mostly small, some medium, a few large
			const auto kind = random() % 100;
			const std::size_t n = kind < 80 ? random() % 256 : kind < 98 ? random() % 16384 : random() % (1u << 20);
			Live live{nullptr, n, 0};
			const auto how = random() % 10;
			if (how == 0) {
				const std::size_t align = std::size_t{32} << (random() % 8);
				live.p = static_cast<unsigned char *>(test_memalign(align, n));
				aligned = aligned && reinterpret_cast<std::uintptr_t>(live.p) % align == 0;
			} else if (how == 1) {
				live.p = static_cast<unsigned char *>(test_calloc(n, 1));
			} else {
				live.p = static_cast<unsigned char *>(test_malloc(n));
			}
			if (live.p == nullptr) {
				continue;	// the arena is full
			}
			aligned = aligned && reinterpret_cast<std::uintptr_t>(live.p) % 16 == 0;
			fill(live, static_cast<unsigned char>(random()));
			lives.push_back(live);
		} else if (choice < 80) {
			const auto at = random() % lives.size();
			intact = intact && holds(lives[at]);
			test_free(lives[at].p);
			lives[at] = lives.back();
			lives.pop_back();
		} else {
			auto &live = lives[random() % lives.size()];
			intact = intact && holds(live);
			const std::size_t n = random() % 2 == 0 ? live.n / 2 + random() % 64 : live.n * 2 + random() % 4096;
			auto *moved = static_cast<unsigned char *>(test_realloc(live.p, n));
			if (moved == nullptr) {
				continue;
			}
			live.p = moved;
			const auto kept = n < live.n ? n : live.n;
			for (std::size_t i = 0; i < kept; ++i) {
				intact = intact && live.p[i] == static_cast<unsigned char>(live.pattern + i);
			}
			live.n = n;
			fill(live, static_cast<unsigned char>(random()));
		}
		if (step % 997 == 0) {
			consistent = consistent && heap_check() >= 0;
		}
	}
	for (const auto &live : lives) {
		intact = intact && holds(live);
		test_free(live.p);
	}
	check(intact, "random: every block kept its bytes");
	check(aligned, "random: every pointer aligned as asked");
	check(consistent, "random: heap consistent throughout");
	const auto free_blocks = heap_check();
	check(free_blocks == 2, "random: all freed, one free block per region");
	const auto info = test_mallinfo();
	check(info.uordblks == info.arena - info.fordblks && info.ordblks == 2, "mallinfo: all free");
}

} // namespace

extern "C" void *test_sbrk(const std::ptrdiff_t increment)
{
	const auto start = brk + gap_next;
	if (increment < 0 || start + static_cast<std::size_t>(increment) > ARENA) {
		errno = ENOMEM;
		return reinterpret_cast<void *>(-1);
	}
	gap_next = 0;
	brk = start + static_cast<std::size_t>(increment);
	return arena + start;
}

int main()
{
	test_basics();
	test_random(1);
	test_random(2);
	std::printf("malloc: %d checks, %d failed\n", checks, failed);
	return failed;
}
