#include "video_memory.h"

#include "qos/modules/memory.h"
#include "qos/spinlock.h"

#include <cstdint>

namespace radeon::video_memory::detail {

constexpr std::uint32_t TEST_WORDS = TESTED / sizeof(std::uint32_t);

struct Mapped {
	std::uint32_t bar;	// the card's memory_bar; 0: a free place
	std::uintptr_t address;
};

Mapped mapped[cards::MOST];
constinit qos::SpinLock mapped_lock;
constinit qos::SpinLock test_lock;	// one test at a time uses the piece

std::uint32_t offset_of_piece(const cards::Found &card)
{
	return card.card.visible_bytes - SIZE;
}

// Different for every word, so that one ending up at another's place shows
std::uint32_t pattern(const std::uint32_t word, const std::uint32_t turned)
{
	return (word * 0x9E3779B1u) ^ turned;
}

} // namespace radeon::video_memory::detail

namespace radeon::video_memory {

std::uintptr_t piece(const cards::Found &card)
{
	const qos::SpinLock::Hold hold{detail::mapped_lock};
	for (auto &one : detail::mapped) {
		if (one.bar == card.memory_bar) {
			return one.address;
		}
		if (one.bar != 0) {
			continue;
		}
		const auto address = card.card.visible_bytes >= 2 * (SIZE + MEASURED)	// the firmware's screen stays out of it
			? memory::map_device(card.memory_bar + detail::offset_of_piece(card), 0, SIZE) : 0;
		if (address != 0) {
			one = {card.memory_bar, address};
		}
		return address;
	}
	return 0;
}

std::uintptr_t map_below(const cards::Found &card, const std::uint32_t bytes)
{
	return memory::map_combining(card.memory_bar + detail::offset_of_piece(card) - MEASURED, 0, bytes);
}

std::uint64_t gpu_address(const cards::Found &card)
{
	return card.card.memory_address + detail::offset_of_piece(card);
}

void flush(const cards::Found &card)
{
	// out of the processor's write buffers first
#if defined(__x86_64__)
	asm volatile("lock add dword ptr [rsp], 0" : : : "memory", "cc");
#else
	asm volatile("lock add dword ptr [esp], 0" : : : "memory", "cc");
#endif
	card.registers.write(registers::FLUSH_WRITES, 1);
	static_cast<void>(card.registers.read(registers::FLUSH_WRITES));	// the write has arrived once this has answered
}

Result test(const cards::Found &card)
{
	const auto address = piece(card);
	if (address == 0) {
		return Result::NOT_MAPPED;
	}
	const qos::SpinLock::Hold hold{detail::test_lock};
	auto *const words = reinterpret_cast<volatile std::uint32_t *>(address);
	for (const std::uint32_t turned : {0u, 0xFFFFFFFFu}) {	// every bit both ways
		for (std::uint32_t word = 0; word < detail::TEST_WORDS; ++word) {
			words[word] = detail::pattern(word, turned);
		}
		flush(card);
		for (std::uint32_t word = 0; word < detail::TEST_WORDS; ++word) {
			if (words[word] != detail::pattern(word, turned)) {
				return Result::WRONG_DATA;
			}
		}
	}
	return Result::DONE;
}

} // namespace radeon::video_memory
