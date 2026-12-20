// Allocator for physical memory (see qos/kernel/frames.h)
#include "qos/kernel/frames.h"
#include "qos/kernel/device_memory.h"
#include "qos/kernel/kernel_layout.h"
#include "qos/kernel/paging.h"
#include "qos/spinlock.h"

#include <cpuid.h>

#include <cstdint>

namespace qos::frames::detail {

constexpr std::uint64_t FOUR_GB = 0x100000000ull;	// where low memory ends
constexpr std::uint32_t LOW_FRAMES = FOUR_GB / FRAME_SIZE;	// 1M frames
constexpr std::uint32_t LOW_MEMORY = 0x100000;		// below 1MB: always in use
constexpr std::uint32_t BITS = 32;	// of a word

constexpr std::uint32_t number_of(const Frame frame) { return static_cast<std::uint32_t>(frame); }

// One bit per frame of a part of the memory, 1 = in use, plus the number of
// free frames and where to start looking for one.
//
// No member initialisers on purpose: the two instances below are then zero in
// .bss with no constructor (a list without frames). start() sets one up.
class FrameUsage {
public:
	// count frames from first on (both multiples of 32), all in use; words: a
	// bit for each
	void start(std::uint32_t *const words, const std::uint32_t first, const std::uint32_t count)
	{
		words_ = words;
		first_ = first;
		count_ = count;
		for (std::uint32_t i = 0; i < count / BITS; ++i) {
			words_[i] = ~0u;
		}
		free_ = 0;
		search_start_ = 0;
	}

	bool has(const std::uint32_t number) const { return number >= first_ && number - first_ < count_; }

	// Frames overlapping [start, end) in use
	void mark_used(const std::uint64_t start, const std::uint64_t end)
	{
		for (std::uint64_t number = start / FRAME_SIZE; number * FRAME_SIZE < end; ++number) {
			if (has(static_cast<std::uint32_t>(number))) {
				mark_used_at(static_cast<std::uint32_t>(number) - first_);
			}
		}
	}

	// Frames entirely inside [start, end) free, as far as they are this list's
	void mark_free(const std::uint64_t start, const std::uint64_t end)
	{
		const std::uint64_t from = (start + FRAME_SIZE - 1) / FRAME_SIZE;	// round up
		const std::uint64_t to = end / FRAME_SIZE;	// round down
		const std::uint64_t last = std::uint64_t{first_} + count_;
		for (std::uint64_t number = from < first_ ? first_ : from; number < to && number < last; ++number) {
			mark_free_at(static_cast<std::uint32_t>(number) - first_);
		}
	}

	void give_back(const std::uint32_t number) { mark_free_at(number - first_); }

	// The lowest free frame, now in use; NONE if there is none
	Frame take_free()
	{
		for (std::uint32_t word = search_start_; word < count_ / BITS; ++word) {
			if (words_[word] == ~0u) {
				continue;	// all 32 in use
			}
			search_start_ = word;
			const std::uint32_t index = word * BITS + __builtin_ctz(~words_[word]);
			mark_used_at(index);
			return static_cast<Frame>(first_ + index);
		}
		search_start_ = count_ / BITS;
		return Frame::NONE;
	}

	// The first of the lowest run of count free frames, now in use; NONE if
	// there is none
	Frame take_free_run(const std::uint32_t count)
	{
		std::uint32_t run = 0;
		for (std::uint32_t index = search_start_ * BITS; index < count_; ++index) {
			run = is_used_at(index) ? 0 : run + 1;
			if (run == count) {
				const auto start = index + 1 - count;
				for (std::uint32_t taken = start; taken <= index; ++taken) {
					mark_used_at(taken);
				}
				return static_cast<Frame>(first_ + start);
			}
		}
		return Frame::NONE;
	}

	std::uint32_t free_count() const { return free_; }

private:
	bool is_used_at(const std::uint32_t index) const { return (words_[index / BITS] >> (index % BITS) & 1) != 0; }

	void mark_used_at(const std::uint32_t index)
	{
		if (!is_used_at(index)) {
			words_[index / BITS] |= 1u << (index % BITS);
			--free_;
		}
	}

	void mark_free_at(const std::uint32_t index)
	{
		if (is_used_at(index)) {
			words_[index / BITS] &= ~(1u << (index % BITS));
			++free_;
			if (index / BITS < search_start_) {
				search_start_ = index / BITS;
			}
		}
	}

	std::uint32_t *words_;
	std::uint32_t first_;	// the number of the frame of bit 0
	std::uint32_t count_;
	std::uint32_t free_;
	std::uint32_t search_start_;	// no free frame in words below this one
};

std::uint32_t low_words[LOW_FRAMES / BITS];	// 128KB
FrameUsage low;
FrameUsage high;	// without frames until init_high()
std::uint32_t usable_frames;
// Programs on the APs take and give back frames (GROW_HEAP) while the boot
// processor loads and frees programs: every change to the lists is made
// under this lock (only for the bits, never while mapping)
constinit SpinLock frame_lock;

// What lies behind the highest address an entry can have: the processor's
// physical address bits (CPUID 0x80000008, else 36 with PAE), and frame
// numbers of 32 bits
std::uint64_t end_of_reach()
{
	constexpr std::uint32_t ADDRESS_SIZES = 0x80000008;
	constexpr std::uint32_t USUAL_BITS = 36;
	constexpr std::uint32_t MOST_BITS = 44;	// 32 of a frame number, 12 in the frame
	if constexpr (!paging::PAE) {
		return FOUR_GB;
	}
	std::uint32_t eax, ebx, ecx, edx;
	const auto bits = __get_cpuid(ADDRESS_SIZES, &eax, &ebx, &ecx, &edx) != 0 ? eax & 0xFF : USUAL_BITS;
	return std::uint64_t{1} << (bits < MOST_BITS ? bits : MOST_BITS);
}

} // namespace qos::frames::detail

using namespace qos::frames::detail;

namespace qos::frames {

QOS_CALL void init(const BootInfo &info)
{
	low.start(low_words, 0, LOW_FRAMES);
	for (std::uint32_t i = 0; i < info.memory_map_count; ++i) {
		const auto &range = info.memory_map[i];
		if (range.type == MemoryRange::USABLE) {
			low.mark_free(range.base, range.base + range.length);
		}
	}

	low.mark_used(0, LOW_MEMORY);
	// QKernel where stage 2 loaded it (it runs at paging::KERNEL_BASE + that)
	low.mark_used(reinterpret_cast<std::uintptr_t>(__text_start) - paging::KERNEL_BASE,
		reinterpret_cast<std::uintptr_t>(__bss_end) - paging::KERNEL_BASE);
	// the files stage 2 loaded (programs, modules)
	for (std::uint32_t i = 0; i < info.file_count && i < BootInfo::FILES_MAX; ++i) {
		low.mark_used(info.files[i].address, std::uint64_t{info.files[i].address} + info.files[i].size);
	}
	// the boot disk in memory (memdisk reports it as reserved; to be sure)
	low.mark_used(info.ram_disk_address, std::uint64_t{info.ram_disk_address} + std::uint64_t{info.ram_disk_sectors} * 512);

	usable_frames = low.free_count();
}

QOS_CALL void init_high(const BootInfo &info)
{
	const auto reach = end_of_reach();
	std::uint64_t end = FOUR_GB;	// of the highest usable range
	for (std::uint32_t i = 0; i < info.memory_map_count; ++i) {
		const auto &range = info.memory_map[i];
		if (range.type == MemoryRange::USABLE && range.base + range.length > end) {
			end = range.base + range.length;
		}
	}
	end = end < reach ? end : reach;
	const auto count = static_cast<std::uint32_t>((end - FOUR_GB) / FRAME_SIZE / BITS * BITS);
	if (count == 0) {
		return;
	}
	const auto words = device_memory::allocate_contiguous(count / 8);
	if (words == 0) {
		return;	// then without
	}
	high.start(reinterpret_cast<std::uint32_t *>(words), LOW_FRAMES, count);	// nobody else runs yet
	for (std::uint32_t i = 0; i < info.memory_map_count; ++i) {
		const auto &range = info.memory_map[i];
		if (range.type == MemoryRange::USABLE) {
			high.mark_free(range.base, range.base + range.length);
		}
	}
	// the low ones its list took are the kernel's, not lost
	usable_frames += high.free_count();
}

QOS_CALL Frame allocate()
{
	const SpinLock::Hold hold{frame_lock};
	const auto frame = high.take_free();
	return frame != Frame::NONE ? frame : low.take_free();
}

QOS_CALL Frame allocate_low()
{
	const SpinLock::Hold hold{frame_lock};
	return low.take_free();
}

QOS_CALL Frame allocate_contiguous(const std::uint32_t count)
{
	if (count == 0) {
		return Frame::NONE;
	}
	const SpinLock::Hold hold{frame_lock};
	return low.take_free_run(count);
}

QOS_CALL void free(const Frame frame)
{
	const auto number = number_of(frame);
	const SpinLock::Hold hold{frame_lock};
	if (high.has(number)) {
		high.give_back(number);
	} else if (low.has(number) && number >= LOW_MEMORY / FRAME_SIZE) {	// below never belongs to the allocator
		low.give_back(number);
	}
}

std::uint32_t free_count()
{
	return low.free_count() + high.free_count();
}

std::uint32_t free_low_count()
{
	return low.free_count();
}

std::uint32_t usable_count()
{
	return usable_frames;
}

} // namespace qos::frames
