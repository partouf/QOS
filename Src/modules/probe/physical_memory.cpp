// Physical memory for probe (physical_memory.h)
#include "physical_memory.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/memory.h"

#include <cstdint>
#include <span>

namespace probe::physical_memory::detail {

constexpr std::uint64_t LOW_MEMORY_END = 0x400000;	// QKernel maps 0 .. 4MB as it is
constexpr std::uint64_t PAGE_SIZE = 4096;
constexpr std::uint32_t MAPPED_PAGES_MAX = 512;	// 2MB of the device window (32MB)

struct MappedPage {
	std::uint64_t physical;
	std::uintptr_t address;
};

qos::SpinLock mapped_lock;	// mapped_pages, mapped_count
MappedPage mapped_pages[MAPPED_PAGES_MAX];
std::uint32_t mapped_count;

// Where the page at physical (page aligned, at or above 4MB) can be
// reached, 0 if nowhere
std::uintptr_t mapped_page(const std::uint64_t physical)
{
	const qos::SpinLock::Hold hold{mapped_lock};
	for (std::uint32_t i = 0; i < mapped_count; ++i) {
		if (mapped_pages[i].physical == physical) {
			return mapped_pages[i].address;
		}
	}
	if (mapped_count == MAPPED_PAGES_MAX) {
		return 0;
	}
	const auto address = memory::map_device(static_cast<std::uint32_t>(physical),
		static_cast<std::uint32_t>(physical >> 32), static_cast<std::uint32_t>(PAGE_SIZE));
	if (address != 0) {
		mapped_pages[mapped_count++] = MappedPage{physical, address};
	}
	return address;
}

// Calls copy(address, offset, length) for each piece of [physical,
// physical + size) within one page; false if a page can't be reached
template <typename Copy>
bool each_piece(std::uint64_t physical, const std::uint32_t size, const Copy &copy)
{
	std::uint32_t done = 0;
	while (done < size) {
		const auto page = physical & ~(PAGE_SIZE - 1);
		const auto in_page = static_cast<std::uint32_t>(physical - page);
		const auto room = static_cast<std::uint32_t>(PAGE_SIZE) - in_page;
		const auto length = size - done < room ? size - done : room;
		// below 4MB the address is the physical one (0 included)
		const auto base = page < LOW_MEMORY_END ? static_cast<std::uintptr_t>(page) : mapped_page(page);
		if (base == 0 && page >= LOW_MEMORY_END) {
			return false;
		}
		copy(reinterpret_cast<volatile std::uint8_t *>(base + in_page), done, length);
		done += length;
		physical += length;
	}
	return true;
}

// Whether whole 32-bit words can be used from address on (aligned, and at
// least one left)
bool is_word_aligned(volatile std::uint8_t *address, const std::uint32_t left)
{
	return (reinterpret_cast<std::uintptr_t>(address) & 3) == 0 && left >= 4;
}

} // namespace probe::physical_memory::detail

namespace probe::physical_memory {

bool read(const std::uint64_t physical, const std::span<char> out)
{
	return detail::each_piece(physical, static_cast<std::uint32_t>(out.size()),
		[&](volatile std::uint8_t *source, const std::uint32_t offset, const std::uint32_t length) {
			std::uint32_t i = 0;
			for (; i < length && !detail::is_word_aligned(source + i, length - i); ++i) {
				out[offset + i] = static_cast<char>(source[i]);
			}
			for (; i + 4 <= length; i += 4) {	// devices' registers want whole words (the HPET)
				const std::uint32_t word = *reinterpret_cast<volatile std::uint32_t *>(source + i);
				memcpy(&out[offset + i], &word, 4);
			}
			for (; i < length; ++i) {
				out[offset + i] = static_cast<char>(source[i]);
			}
		});
}

bool write(const std::uint64_t physical, const std::span<const char> data)
{
	return detail::each_piece(physical, static_cast<std::uint32_t>(data.size()),
		[&](volatile std::uint8_t *target, const std::uint32_t offset, const std::uint32_t length) {
			std::uint32_t i = 0;
			for (; i < length && !detail::is_word_aligned(target + i, length - i); ++i) {
				target[i] = static_cast<std::uint8_t>(data[offset + i]);
			}
			for (; i + 4 <= length; i += 4) {
				std::uint32_t word = 0;
				memcpy(&word, &data[offset + i], 4);
				*reinterpret_cast<volatile std::uint32_t *>(target + i) = word;
			}
			for (; i < length; ++i) {
				target[i] = static_cast<std::uint8_t>(data[offset + i]);
			}
		});
}

} // namespace probe::physical_memory
