#pragma once
// The firmware file lib/bce.fw (made by tools/bce_firmware.py, whose
// comment gives its layout): read and checked here, without touching the
// chip. Plain C++ (the host test tools/tests/bce_firmware_test.cpp builds
// it as well).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace bce::firmware {

// What a part is for: one of the chip's five processors, or one of the
// two programs of its RV2P engine
enum class Target : std::uint32_t {
	RXP = 1,
	TXP = 2,
	TPAT = 3,
	COM = 4,
	CP = 5,
	RV2P_PROGRAM_1 = 6,
	RV2P_PROGRAM_2 = 7,
};
constexpr std::uint32_t TARGETS = 7;

enum class Kind : std::uint32_t {
	START = 0,	// address: where the processor starts running
	CONTENTS = 1,	// words to write at address
	ZEROS = 2,	// length zero bytes at address
};

// Where the processors' images are linked: their scratchpad starts there
constexpr std::uint32_t PROCESSOR_VIEW = 0x08000000;
// How far into a scratchpad an image may reach (a check, not the hardware's size)
constexpr std::uint32_t SCRATCHPAD_REACH = 0x20000;

struct Part {
	Target target;
	Kind kind;
	std::uint32_t address;
	std::uint32_t length;	// bytes, a multiple of 4
	std::span<const std::byte> contents;	// CONTENTS only: length bytes in the file
};

struct Firmware {
	std::uint32_t release;	// major << 16 | minor << 8 | fix
	std::string_view notice;	// the copyright notice that goes with it
	std::vector<Part> parts;	// in the file's order
};

// The file's parts, checked: its layout, every processor's parts within its
// scratchpad and one start each, both RV2P programs present, nothing left
// over; nullopt if it is no such file. The parts point into file.
std::optional<Firmware> parse(std::span<const std::byte> file);

// The bytes the parts of target write (contents and zeros)
std::uint32_t bytes_for(const Firmware &firmware, Target target);

// "RXP", "RV2P 1", ...
std::string_view name_of(Target target);

} // namespace bce::firmware
