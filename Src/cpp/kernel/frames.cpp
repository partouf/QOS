// Allocator for physical memory (see qos/kernel/frames.h)
#include "qos/kernel/frames.h"
#include "qos/kernel/kernel_layout.h"
#include "qos/spinlock.h"

#include <cstdint>

// Internal to this file
namespace qos::frames::detail {

constexpr std::uint64_t ADDRESS_SPACE = 0x100000000ull;	// 4GB, all a 32-bit address reaches
constexpr std::uint32_t FRAME_COUNT = ADDRESS_SPACE / FRAME_SIZE;	// 1M frames
constexpr std::uint32_t LOW_MEMORY = 0x100000;		// below 1MB: always in use

// One bit per frame of the address space, 1 = in use (128KB), plus the
// number of free frames and where to start looking for one.
//
// No member initialisers on purpose: the one instance below is then zero in
// .bss with no constructor (initialising the array would put 128KB into the
// image, partial initialisers a global constructor). reset() sets it up.
class FrameUsage {
public:
	// Every frame in use
	void reset()
	{
		for (auto &word : words_) {
			word = ~0u;
		}
		free_ = 0;
		search_start_ = 0;
	}

	bool is_used(const std::uint32_t frame) const
	{
		return (words_[frame / 32] >> (frame % 32)) & 1;
	}

	void mark_used(const std::uint32_t frame)
	{
		if (!is_used(frame)) {
			words_[frame / 32] |= 1u << (frame % 32);
			--free_;
		}
	}

	void mark_free(const std::uint32_t frame)
	{
		if (is_used(frame)) {
			words_[frame / 32] &= ~(1u << (frame % 32));
			++free_;
			if (frame / 32 < search_start_) {
				search_start_ = frame / 32;
			}
		}
	}

	// Frames overlapping [start, end) in use
	void mark_used(const std::uint64_t start, const std::uint64_t end)
	{
		for (std::uint64_t frame = start / FRAME_SIZE; frame * FRAME_SIZE < end && frame < FRAME_COUNT; ++frame) {
			mark_used(static_cast<std::uint32_t>(frame));
		}
	}

	// Frames entirely inside [start, end) free; nothing above 4GB
	void mark_free(const std::uint64_t start, const std::uint64_t end)
	{
		const std::uint64_t first = (start + FRAME_SIZE - 1) / FRAME_SIZE;	// round up
		std::uint64_t last = end / FRAME_SIZE;					// round down
		if (last > FRAME_COUNT) {
			last = FRAME_COUNT;
		}
		for (std::uint64_t frame = first; frame < last; ++frame) {
			mark_free(static_cast<std::uint32_t>(frame));
		}
	}

	// Lowest free frame, now in use; FRAME_COUNT if there is none
	std::uint32_t take_free()
	{
		for (std::uint32_t word = search_start_; word < FRAME_COUNT / 32; ++word) {
			if (words_[word] == ~0u) {
				continue;	// all 32 in use
			}
			search_start_ = word;
			const std::uint32_t frame = word * 32 + __builtin_ctz(~words_[word]);
			mark_used(frame);
			return frame;
		}
		search_start_ = FRAME_COUNT / 32;
		return FRAME_COUNT;
	}

	// The lowest run of count free frames, now in use: its first frame;
	// FRAME_COUNT if there is none
	std::uint32_t take_free_run(const std::uint32_t count)
	{
		std::uint32_t run = 0;
		for (std::uint32_t frame = search_start_ * 32; frame < FRAME_COUNT; ++frame) {
			run = is_used(frame) ? 0 : run + 1;
			if (run == count) {
				const auto first = frame + 1 - count;
				for (std::uint32_t taken = first; taken <= frame; ++taken) {
					mark_used(taken);
				}
				return first;
			}
		}
		return FRAME_COUNT;
	}

	std::uint32_t free_count() const { return free_; }

private:
	std::uint32_t words_[FRAME_COUNT / 32];
	std::uint32_t free_;
	std::uint32_t search_start_;	// no free frame in words below this one
};

FrameUsage frame_usage;
std::uint32_t usable_frames;
// Programs on the APs take and give back frames (GROW_HEAP) while the boot
// processor loads and frees programs: every change to frame_usage is made
// under this lock (only for the bitmap, never while mapping)
constinit SpinLock frame_lock;

} // namespace qos::frames::detail

using namespace qos::frames::detail;

namespace qos::frames {

QOS_CALL void init(const BootInfo &info)
{
	frame_usage.reset();

	for (std::uint32_t i = 0; i < info.memory_map_count; ++i) {
		const auto &range = info.memory_map[i];
		if (range.type == MemoryRange::USABLE) {
			frame_usage.mark_free(range.base, range.base + range.length);
		}
	}

	frame_usage.mark_used(0, LOW_MEMORY);
	frame_usage.mark_used(reinterpret_cast<std::uintptr_t>(__text_start), reinterpret_cast<std::uintptr_t>(__bss_end));
	// the files stage 2 loaded (programs, modules)
	for (std::uint32_t i = 0; i < info.file_count && i < BootInfo::FILES_MAX; ++i) {
		frame_usage.mark_used(info.files[i].address, std::uint64_t{info.files[i].address} + info.files[i].size);
	}
	// the boot disk in memory (memdisk reports it as reserved; to be sure)
	frame_usage.mark_used(info.ram_disk_address, std::uint64_t{info.ram_disk_address} + std::uint64_t{info.ram_disk_sectors} * 512);

	usable_frames = frame_usage.free_count();
}

QOS_CALL std::uintptr_t allocate()
{
	std::uint32_t frame;
	{
		const SpinLock::Hold hold{frame_lock};
		frame = frame_usage.take_free();
	}
	return frame < FRAME_COUNT ? static_cast<std::uintptr_t>(frame) * FRAME_SIZE : 0;
}

QOS_CALL std::uintptr_t allocate_contiguous(const std::uint32_t count)
{
	if (count == 0) {
		return 0;
	}
	std::uint32_t first;
	{
		const SpinLock::Hold hold{frame_lock};
		first = frame_usage.take_free_run(count);
	}
	return first < FRAME_COUNT ? static_cast<std::uintptr_t>(first) * FRAME_SIZE : 0;
}

QOS_CALL void free(const std::uintptr_t address)
{
	if (address >= LOW_MEMORY) {	// low memory never belongs to the allocator
		const SpinLock::Hold hold{frame_lock};
		frame_usage.mark_free(address / FRAME_SIZE);
	}
}

std::uint32_t free_count()
{
	return frame_usage.free_count();
}

std::uint32_t usable_count()
{
	return usable_frames;
}

} // namespace qos::frames
