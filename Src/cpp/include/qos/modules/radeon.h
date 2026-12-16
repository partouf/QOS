#pragma once

// The interface of the module radeon (Src/modules/radeon/): AMD GPUs of
// the Evergreen generation with the memory of the machine itself, the
// "Palm" in an E-350 (Radeon HD 6310 and its like, Docs/Radeon.md). Other
// AMD cards are left alone: those that work differently get a module of
// their own. Plain C++: it needs nothing from QOS.
//
// When the module starts it only reads: which card, how much memory. The
// rest happens when asked, so a card that hangs doesn't hang the boot.
//
//   radeon::Card card;
//   for (std::uint32_t index = 0; radeon::card(index, card); ++index) { ... }

#include <cstdint>
#include <span>

namespace radeon {

struct Card {
	std::uint64_t memory_address;	// where the GPU sees its own memory
	std::uint32_t memory_bytes;	// all of it
	std::uint32_t visible_bytes;	// of those, from the start: what the processor can reach
	std::uint16_t device;		// PCI device ID
	std::uint8_t bus;
	std::uint8_t slot;
	std::uint8_t function;
	std::uint8_t reserved[11];
};
static_assert(sizeof(Card) == 32);

// radeon::card(index, out) -> fills a Card (out exactly sizeof(Card)
// bytes) for the index-th card; false past the last. Call the overload
// below.
[[nodiscard]] bool card(std::uint32_t index, std::span<char> out);

[[nodiscard]] inline bool card(const std::uint32_t index, Card &card)
{
	return radeon::card(index, std::span<char>{reinterpret_cast<char *>(&card), sizeof(card)});
}

enum class Result : std::uint32_t {
	DONE = 0,
	NO_CARD = 1,	// none with that index
	NOT_MAPPED = 2,	// no room to map its memory
	WRONG_DATA = 3,	// what was read isn't what was written
};

// radeon::test_memory(index) -> a Result: 64KB of the card's memory written
// and read back by the processor, in the piece the module keeps for itself
// (away from the screen's). Only for modules and programs of groups 0 to 2.
std::uint32_t test_memory(std::uint32_t index);

} // namespace radeon
