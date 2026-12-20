#pragma once
// A table without a fixed size, for QKernel's lists of threads, tasks,
// waiters and programs: each entry is a block of its own on the kernel heap
// (qos/kernel/heap.h), on a list. Entries are never moved or freed, so a
// pointer to one stays valid for good (other cores keep them); a free entry
// is reused by its owner (it says what free means), and a new one is made
// only when none is. So the table grows to the most entries in use at once.
//
// Adding: make() outside any lock (the heap's own lock is taken), then
// append() under the lock the owner keeps its entries under, then use it.
// Reading: begin()/end() see every entry appended before, also without
// that lock (append publishes the entry with a release store, the walk
// reads with acquire), so a core may walk the table while another adds.
//
//   constinit GrowingTable<Thread> table;
//   for (auto &thread : table) { ... }
//   auto *made = table.make();	// nullptr: the heap is full
//   { const SpinLock::Hold hold{lock}; table.append(*made); }
#include "qos/kernel/heap.h"

#include <cstdint>
#include <new>

namespace qos {

template <typename Item>
class GrowingTable {
public:
	struct Entry {
		Item item;
		Entry *next;
	};

	class Iterator {
	public:
		explicit Iterator(Entry *entry) : entry_{entry} {}
		Item &operator*() const { return entry_->item; }
		Item *operator->() const { return &entry_->item; }
		Iterator &operator++()
		{
			entry_ = __atomic_load_n(&entry_->next, __ATOMIC_ACQUIRE);
			return *this;
		}
		bool operator==(const Iterator &other) const { return entry_ == other.entry_; }

	private:
		Entry *entry_;
	};

	constexpr GrowingTable() = default;

	// A new entry, Item{} in it, not in the table yet; nullptr if the heap
	// is full (outside the owner's lock)
	Entry *make()
	{
		auto *memory = heap::allocate(sizeof(Entry));
		return memory != nullptr ? new (memory) Entry{Item{}, nullptr} : nullptr;
	}

	// Put made at the end, under the owner's lock (one adder at a time)
	void append(Entry &made)
	{
		if (last_ == nullptr) {
			__atomic_store_n(&first_, &made, __ATOMIC_RELEASE);
		} else {
			__atomic_store_n(&last_->next, &made, __ATOMIC_RELEASE);
		}
		last_ = &made;
	}

	Iterator begin() const { return Iterator{__atomic_load_n(&first_, __ATOMIC_ACQUIRE)}; }
	Iterator end() const { return Iterator{nullptr}; }

	// The entry after item, wrapping round to the first (item nullptr: the
	// first); nullptr if the table is empty. For a round-robin walk.
	Item *after(Item *item) const
	{
		auto *entry = item != nullptr ? __atomic_load_n(&entry_of(*item).next, __ATOMIC_ACQUIRE) : nullptr;
		if (entry == nullptr) {
			entry = __atomic_load_n(&first_, __ATOMIC_ACQUIRE);
		}
		return entry != nullptr ? &entry->item : nullptr;
	}

	// The place of item in the table (0, 1, ...), or the item at a place
	// (nullptr past the end): a walk
	std::uint32_t place_of(const Item &item) const
	{
		std::uint32_t place = 0;
		for (const auto &candidate : *this) {
			if (&candidate == &item) {
				return place;
			}
			++place;
		}
		return place;
	}
	Item *at(std::uint32_t place) const
	{
		for (auto &candidate : *this) {
			if (place-- == 0) {
				return &candidate;
			}
		}
		return nullptr;
	}

	// Entries in the table
	std::uint32_t size() const
	{
		std::uint32_t count = 0;
		for ([[maybe_unused]] const auto &item : *this) {
			++count;
		}
		return count;
	}

private:
	static Entry &entry_of(Item &item)
	{
		return *reinterpret_cast<Entry *>(&item);	// item is an Entry's first member
	}

	Entry *first_ = nullptr;
	Entry *last_ = nullptr;
};

} // namespace qos
