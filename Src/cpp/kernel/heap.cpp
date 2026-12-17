// The kernel heap (see qos/kernel/heap.h)
#include "qos/kernel/heap.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/paging.h"
#include "qos/spinlock.h"

#include <cstdint>

// Internal to this file
namespace qos::heap::detail {

constexpr std::uint32_t ALIGNMENT = 16;

// Before every block; a free block also holds its list links where the
// caller's bytes would be
struct alignas(ALIGNMENT) Header {
	std::uint32_t size;	// the whole block, header included
	std::uint32_t previous_size;	// the block before it (0: the first)
	std::uint32_t is_free;
	std::uint32_t magic;
};
static_assert(sizeof(Header) == ALIGNMENT);

struct FreeLinks {
	Header *next;
	Header *previous;
};

constexpr std::uint32_t MAGIC = 0x50414548;	// "HEAP"
constexpr std::uint32_t MIN_BLOCK = sizeof(Header) + ALIGNMENT;	// room for the links
constexpr std::uintptr_t PAGE_SIZE = paging::PAGE_SIZE;

SpinLock lock;
std::uintptr_t top = paging::KERNEL_HEAP_START;	// the end of the last block
std::uintptr_t mapped_end = paging::KERNEL_HEAP_START;	// pages mapped up to here
Header *first_free;	// the free list
Header *last;	// the block that ends at top (nullptr: none yet)
std::uint32_t used_bytes;

FreeLinks &links(Header *block)
{
	return *reinterpret_cast<FreeLinks *>(block + 1);
}

Header *next_of(Header *block)
{
	const auto next = reinterpret_cast<std::uintptr_t>(block) + block->size;
	return next < top ? reinterpret_cast<Header *>(next) : nullptr;
}

Header *previous_of(Header *block)
{
	return block->previous_size == 0 ? nullptr
		: reinterpret_cast<Header *>(reinterpret_cast<std::uintptr_t>(block) - block->previous_size);
}

void unlink(Header *block)
{
	auto &own = links(block);
	if (own.previous != nullptr) {
		links(own.previous).next = own.next;
	} else {
		first_free = own.next;
	}
	if (own.next != nullptr) {
		links(own.next).previous = own.previous;
	}
}

void push(Header *block)
{
	block->is_free = 1;
	links(block) = FreeLinks{first_free, nullptr};
	if (first_free != nullptr) {
		links(first_free).previous = block;
	}
	first_free = block;
}

// The block after block learns its new size
void tell_next(Header *block)
{
	if (auto *next = next_of(block)) {
		next->previous_size = block->size;
	}
}

// Map pages so that [start, end) is usable; false if the area or the frames
// run out (what was mapped stays mapped: the heap keeps it)
bool map_up_to(const std::uint64_t end)
{
	if (end > paging::KERNEL_HEAP_END) {
		return false;
	}
	while (mapped_end < end) {
		const auto frame = frames::allocate_low();
		if (frame == frames::Frame::NONE) {
			return false;
		}
		if (!paging::map(mapped_end, frame, paging::WRITABLE | paging::NO_EXECUTE)) {
			frames::free(frame);
			return false;
		}
		mapped_end += PAGE_SIZE;
	}
	return true;
}

// A block of size bytes (a multiple of ALIGNMENT) at the top: the last
// block grown if it is free, else a new one; nullptr if the heap can't grow
Header *grow(const std::uint32_t size)
{
	if (last != nullptr && last->is_free != 0) {
		const auto missing = size - last->size;
		if (!map_up_to(std::uint64_t{top} + missing)) {
			return nullptr;
		}
		unlink(last);
		top += missing;
		last->size = size;
		return last;
	}
	if (!map_up_to(std::uint64_t{top} + size)) {
		return nullptr;
	}
	auto *block = reinterpret_cast<Header *>(top);
	*block = Header{size, last != nullptr ? last->size : 0, 0, MAGIC};
	top += size;
	last = block;
	return block;
}

// Take size bytes of the free block (unlinked), giving the rest back as a
// block of its own when it is big enough
void split(Header *block, const std::uint32_t size)
{
	if (block->size - size < MIN_BLOCK) {
		return;
	}
	auto *rest = reinterpret_cast<Header *>(reinterpret_cast<std::uintptr_t>(block) + size);
	*rest = Header{block->size - size, size, 1, MAGIC};
	block->size = size;
	tell_next(rest);
	if (last == block) {
		last = rest;
	}
	push(rest);
}

} // namespace qos::heap::detail

using namespace qos::heap::detail;

namespace qos::heap {

QOS_CALL void *allocate(const std::uint32_t size)
{
	if (size > paging::KERNEL_HEAP_END - paging::KERNEL_HEAP_START) {
		return nullptr;
	}
	std::uint32_t needed = (size + sizeof(Header) + ALIGNMENT - 1) & ~(ALIGNMENT - 1);
	needed = needed < MIN_BLOCK ? MIN_BLOCK : needed;
	const SpinLock::Hold hold{lock};
	Header *block = first_free;
	while (block != nullptr && block->size < needed) {
		block = links(block).next;
	}
	if (block != nullptr) {
		unlink(block);
	} else {
		block = grow(needed);
		if (block == nullptr) {
			return nullptr;
		}
	}
	split(block, needed);
	block->is_free = 0;
	used_bytes += block->size;
	return block + 1;
}

QOS_CALL void free(void *pointer)
{
	if (pointer == nullptr) {
		return;
	}
	auto *block = static_cast<Header *>(pointer) - 1;
	const SpinLock::Hold hold{lock};
	if (block->magic != MAGIC || block->is_free != 0) {
		return;	// not a block, or freed twice: left alone
	}
	used_bytes -= block->size;
	// join the free neighbours: the next one into this, this into the previous
	if (auto *next = next_of(block); next != nullptr && next->is_free != 0) {
		unlink(next);
		if (last == next) {
			last = block;
		}
		block->size += next->size;
		next->magic = 0;
	}
	if (auto *previous = previous_of(block); previous != nullptr && previous->is_free != 0) {
		unlink(previous);
		if (last == block) {
			last = previous;
		}
		previous->size += block->size;
		block->magic = 0;
		block = previous;
	}
	tell_next(block);
	push(block);
}

QOS_CALL std::uint32_t used()
{
	const SpinLock::Hold hold{lock};
	return used_bytes;
}

QOS_CALL std::uint32_t mapped()
{
	const SpinLock::Hold hold{lock};
	return mapped_end - paging::KERNEL_HEAP_START;
}

} // namespace qos::heap
