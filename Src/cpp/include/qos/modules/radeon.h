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
	BUSY = 4,	// the copy engine runs already, or hangs; or pictures are on: nothing was done
	NO_ANSWER = 5,	// the copy engine didn't do it in time (engine says how far it got); switched off
	NO_MODE = 6,	// the firmware left no mode to show a picture in, or pictures aren't on
	OUTSIDE = 7,	// not in the picture
};

// radeon::test_memory(index) -> a Result: 64KB of the card's memory written
// and read back by the processor, in the piece the module keeps for itself
// (away from the screen's). Only for modules and programs of clearances 0 to 2.
std::uint32_t test_memory(std::uint32_t index);

// radeon::test_engine(index) -> a Result: the card's copy engine started,
// made to write one word into that piece of memory, and stopped. Only for
// modules and programs of clearances 0 to 2.
std::uint32_t test_engine(std::uint32_t index);

// radeon::test_copy(index) -> a Result: the engine fills 128KB, then copies
// 128KB, in 256 pieces; the processor checks every word. Clearances 0 to 2.
std::uint32_t test_copy(std::uint32_t index);

// How fast, in MB (1,000,000 bytes) per second
struct Speeds {
	std::uint32_t card_fills;	// the card's engine, its own memory, 16MB at a time
	std::uint32_t card_copies;
	std::uint32_t processor_fills;	// the processor, the card's memory, uncached as modules have it
	std::uint32_t processor_copies;
	std::uint32_t normal_fills;	// the processor, normal memory, 128KB at a time (so from its caches)
	std::uint32_t normal_copies;
};
static_assert(sizeof(Speeds) == 24);

// radeon::measure(index, out) -> a Result, and on DONE a Speeds in out
// (exactly sizeof(Speeds) bytes); takes about half a second. Clearances 0 to 2.
// Call the overload below.
std::uint32_t measure(std::uint32_t index, std::span<char> out);

[[nodiscard]] inline Result measure(const std::uint32_t index, Speeds &speeds)
{
	return static_cast<Result>(radeon::measure(index, std::span<char>{reinterpret_cast<char *>(&speeds), sizeof(speeds)}));
}

// Pictures instead of the text screen, for trying the card out. All for
// clearances 0 to 2 only, all give a Result. Pixels are 0x00RRGGBB, (0, 0) is
// the top left. There are two pictures: one is shown, the calls
// below draw in the other until flip. What is printed meanwhile is there again
// after screen_off.
struct Screen {
	std::uint32_t width;
	std::uint32_t height;
};
// radeon::screen_on(index, out) -> both pictures black and one shown, a
// Screen in out (exactly sizeof(Screen) bytes)
std::uint32_t screen_on(std::uint32_t index, std::span<char> out);
// radeon::screen_off(index): the text again
std::uint32_t screen_off(std::uint32_t index);
// radeon::fill(index, x, y, width, height, colour): by the GPU
std::uint32_t fill(std::uint32_t index, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height,
	std::uint32_t colour);
// radeon::copy(index, x, y, width, height, to_x, to_y): by the GPU, from the
// picture that is shown
std::uint32_t copy(std::uint32_t index, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height,
	std::uint32_t to_x, std::uint32_t to_y);
// radeon::put(index, x, y, width, pixels): the caller's pixels, rows of
// width
std::uint32_t put(std::uint32_t index, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::span<const char> pixels);
// radeon::flip(index): the picture drawn in is shown, from the next frame on
std::uint32_t flip(std::uint32_t index);

// radeon::text_on(index) -> a Result: the terminals drawn in a picture, with
// as many columns and rows as fit, instead of VGA text;
// radeon::text_off(index): back. Clearances 0 to 2.
std::uint32_t text_on(std::uint32_t index);
std::uint32_t text_off(std::uint32_t index);

// radeon::sound_on(index) -> a Result: the screen's cable used as HDMI, with
// sound (the firmware uses it as DVI): what the module hdaudio plays on the
// card's own output (hdaudio::Kind::HDMI) goes along from then on.
// radeon::sound_off(index): DVI again. Clearances 0 to 2.
std::uint32_t sound_on(std::uint32_t index);
std::uint32_t sound_off(std::uint32_t index);

// The copy engine's registers, as they are now (what they mean:
// Src/modules/radeon/registers.h)
struct Engine {
	std::uint32_t ring_control;
	std::uint32_t ring_base;
	std::uint32_t read_pointer;	// equal to write_pointer: it has taken every command
	std::uint32_t write_pointer;
	std::uint32_t status;		// bit 0: idle
	std::uint32_t graphics_status;
	std::uint32_t system_status;
	std::uint32_t aperture_first;
	std::uint32_t aperture_last;
};
static_assert(sizeof(Engine) == 36);

// radeon::engine(index, out) -> fills an Engine (out exactly
// sizeof(Engine) bytes); false if there is no such card. Only reads. Call
// the overload below.
[[nodiscard]] bool engine(std::uint32_t index, std::span<char> out);

[[nodiscard]] inline bool engine(const std::uint32_t index, Engine &engine)
{
	return radeon::engine(index, std::span<char>{reinterpret_cast<char *>(&engine), sizeof(engine)});
}

} // namespace radeon
