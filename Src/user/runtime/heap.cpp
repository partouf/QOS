// The heap of a user program: malloc / free / realloc / calloc and
// operator new / delete, on top of the pages the kernel hands out
// (qos::runtime::grow_heap, the GROW_HEAP system call). Deliberately simple
// for now:
//
//   - Size classes: a request is rounded up to 16, 32, 64, ... 2048 bytes,
//     or to a whole page's worth (PAGE_BLOCK_SIZE, 4080 bytes). Anything
//     bigger is refused (malloc returns nullptr).
//   - Every page holds blocks of one size. A 16-byte PageHeader at the
//     start of the page says which, so free(p) finds the size through
//     p & ~0xFFF: no header per block, no searching, no merging.
//   - Each class has a free list, linked through the free blocks
//     themselves. When it is empty, the allocator takes a fresh page from
//     the kernel and cuts it into blocks.
//   - Pages are never given back to the kernel; they go when the program
//     exits.
//
// Blocks are 16-byte aligned (alignof(std::max_align_t)). Not thread-safe
// (there are no threads).
#include "qos/memory.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/heap.h"
#include "qos/runtime/program.h"
#include "qos/runtime/system_call.h"

#include <cstddef>
#include <cstdint>
#include <new>

using namespace std::literals;

namespace qos::runtime {

// The system call underneath (qos/runtime/heap.h)
void *grow_heap(const std::uint32_t pages)
{
	const auto address = system_call(syscall::GROW_HEAP, pages);
	return address == syscall::ERROR ? nullptr : reinterpret_cast<void *>(address);
}

} // namespace qos::runtime

namespace qos::runtime::heap::detail {

constexpr std::uintptr_t PAGE_SIZE = 4096;
constexpr std::uint32_t MAGIC = 0x50414548;	// "HEAP"

struct alignas(16) PageHeader {
	std::uint32_t magic;
	std::uint32_t block_size;
};
static_assert(sizeof(PageHeader) == 16);

constexpr std::size_t FIRST_BLOCK_OFFSET = sizeof(PageHeader);
constexpr std::size_t PAGE_BLOCK_SIZE = PAGE_SIZE - FIRST_BLOCK_OFFSET;	// the biggest request

// 16, 32, ..., 2048, then one block per page
constexpr std::size_t CLASS_SIZES[] = {16, 32, 64, 128, 256, 512, 1024, 2048, PAGE_BLOCK_SIZE};
constexpr std::size_t CLASS_COUNT = sizeof(CLASS_SIZES) / sizeof(CLASS_SIZES[0]);

struct FreeBlock {
	FreeBlock *next;
};

FreeBlock *free_lists[CLASS_COUNT];	// .bss: all empty

// The class a request fits in; CLASS_COUNT if it is too big
std::size_t class_of(const std::size_t size)
{
	std::size_t c = 0;
	while (c < CLASS_COUNT && CLASS_SIZES[c] < size) {
		++c;
	}
	return c;
}

PageHeader &header_of(const void *block)
{
	return *reinterpret_cast<PageHeader *>(reinterpret_cast<std::uintptr_t>(block) & ~(PAGE_SIZE - 1));
}

// A fresh page cut into blocks of class c, all on its free list
bool refill(const std::size_t c)
{
	auto *page = static_cast<std::uint8_t *>(qos::runtime::grow_heap(1));
	if (page == nullptr) {
		return false;
	}
	const auto size = CLASS_SIZES[c];
	*reinterpret_cast<PageHeader *>(page) = PageHeader{MAGIC, static_cast<std::uint32_t>(size)};
	// pushed back to front, so they come out in address order
	for (std::size_t i = PAGE_BLOCK_SIZE / size; i > 0; --i) {
		auto *block = reinterpret_cast<FreeBlock *>(page + FIRST_BLOCK_OFFSET + (i - 1) * size);
		block->next = free_lists[c];
		free_lists[c] = block;
	}
	return true;
}

[[noreturn]] void out_of_memory()
{
	qos::runtime::stream::err().write("out of memory (or a request over 4080 bytes)\n"sv);
	qos::runtime::exit(qos::syscall::ERROR);
}

} // namespace qos::runtime::heap::detail

using namespace qos::runtime::heap::detail;

extern "C" void *malloc(const std::size_t size) noexcept
{
	const auto c = class_of(size == 0 ? 1 : size);
	if (c == CLASS_COUNT || (free_lists[c] == nullptr && !refill(c))) {
		return nullptr;
	}
	auto *block = free_lists[c];
	free_lists[c] = block->next;
	return block;
}

extern "C" void free(void *block) noexcept
{
	if (block == nullptr) {
		return;
	}
	const auto &header = header_of(block);
	if (header.magic != MAGIC) {
		qos::runtime::stream::err().write("free: not a heap block\n"sv);
		qos::runtime::exit(qos::syscall::ERROR);
	}
	auto *free_block = static_cast<FreeBlock *>(block);
	const auto c = class_of(header.block_size);
	free_block->next = free_lists[c];
	free_lists[c] = free_block;
}

extern "C" void *calloc(const std::size_t count, const std::size_t size) noexcept
{
	if (size != 0 && count > PAGE_BLOCK_SIZE / size) {
		return nullptr;
	}
	void *block = malloc(count * size);
	if (block != nullptr) {
		memset(block, 0, count * size);
	}
	return block;
}

extern "C" void *realloc(void *block, const std::size_t size) noexcept
{
	if (block == nullptr) {
		return malloc(size);
	}
	const std::size_t block_size_now = header_of(block).block_size;
	if (size <= block_size_now) {
		return block;	// still fits (blocks don't shrink)
	}
	void *bigger = malloc(size);
	if (bigger != nullptr) {
		memcpy(bigger, block, block_size_now);
		free(block);
	}
	return bigger;
}

// No exceptions: a failed new ends the program instead of returning nullptr
void *operator new(const std::size_t size)
{
	void *block = malloc(size);
	if (block == nullptr) {
		out_of_memory();
	}
	return block;
}

void *operator new[](const std::size_t size) { return operator new(size); }
void operator delete(void *block) noexcept { free(block); }
void operator delete[](void *block) noexcept { free(block); }
void operator delete(void *block, std::size_t) noexcept { free(block); }
void operator delete[](void *block, std::size_t) noexcept { free(block); }
