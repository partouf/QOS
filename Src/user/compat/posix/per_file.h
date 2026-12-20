#pragma once
// A table by open file (or descriptor) number that grows as numbers are
// used: what each kind keeps per open file (files.cpp's records, sockets,
// pipes, ...) and the descriptor table itself. Records come in blocks of
// BLOCK, made the first time a number in them is used, and never move: a
// reference stays good while other threads open more (a socket's record
// while its thread waits). Looking up takes no lock; making a block is one
// compare-and-swap (two threads that make the same one at once: one is
// kept). How many numbers a program may use is RLIMIT_NOFILE's business
// (descriptors.cpp), not this table's: it holds up to CAPACITY. Three
// levels: a fixed array of PAGES pointers, pages of PAGE block pointers
// and the blocks, both made on first use.

#include <atomic>
#include <cstddef>
#include <new>

namespace qos::posix {

template <typename Record>
class PerFile {
public:
	static constexpr std::size_t BLOCK = 128;	// records in a block
	static constexpr std::size_t PAGE = 128;	// blocks in a directory page
	static constexpr std::size_t PAGES = 64;	// 1M numbers: Linux's largest RLIMIT_NOFILE
	static constexpr std::size_t CAPACITY = BLOCK * PAGE * PAGES;

	// What a number's record is before anyone used it
	using FirstValue = Record (*)(std::size_t number);

	constexpr PerFile() = default;
	constexpr explicit PerFile(const FirstValue first_value) : first_value_(first_value) {}
	PerFile(const PerFile &) = delete;
	PerFile &operator=(const PerFile &) = delete;

	// number's record (below CAPACITY); its block is made if it isn't there
	// yet; nullptr past CAPACITY or without memory for it
	Record *at(const std::size_t number)
	{
		if (number >= CAPACITY) {
			return nullptr;
		}
		auto *page = made(pages_[number / (BLOCK * PAGE)], [] { return new (std::nothrow) Slots[PAGE]{}; });
		if (page == nullptr) {
			return nullptr;
		}
		auto *block = made(page[number / BLOCK % PAGE], [this, number] { return make_block(number - number % BLOCK); });
		return block != nullptr ? &block[number % BLOCK] : nullptr;
	}

	Record &operator[](const std::size_t number) { return *at(number); }

	// Whether number's record was ever made (one that wasn't is as first_value has it)
	bool has(const std::size_t number) const
	{
		if (number >= CAPACITY) {
			return false;
		}
		const auto *page = pages_[number / (BLOCK * PAGE)].load(std::memory_order_acquire);
		return page != nullptr && page[number / BLOCK % PAGE].load(std::memory_order_acquire) != nullptr;
	}

private:
	using Slots = std::atomic<Record *>;

	// What slot points to, made by make if nothing is there yet (two
	// threads at once: the first one's is kept, the other's deleted)
	template <typename Pointer, typename Make>
	static Pointer *made(std::atomic<Pointer *> &slot, const Make &make)
	{
		Pointer *there = slot.load(std::memory_order_acquire);
		if (there != nullptr) {
			return there;
		}
		Pointer *fresh = make();
		if (fresh == nullptr) {
			return nullptr;
		}
		if (!slot.compare_exchange_strong(there, fresh, std::memory_order_acq_rel)) {
			delete[] fresh;
			return there;
		}
		return fresh;
	}

	Record *make_block(const std::size_t first)
	{
		auto *block = new (std::nothrow) Record[BLOCK]{};
		if (block != nullptr && first_value_ != nullptr) {
			for (std::size_t i = 0; i < BLOCK; ++i) {
				block[i] = first_value_(first + i);
			}
		}
		return block;
	}

	std::atomic<Slots *> pages_[PAGES] = {};
	FirstValue first_value_ = nullptr;
};

} // namespace qos::posix
