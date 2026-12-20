// A module's image in the module area (module_image.cpp): its reserved
// size, its pages, copying and relocating it
#pragma once

#include "qos/kernel/elf.h"
#include "qos/kernel/symbols.h"

#include <cstdint>

namespace qos::module::detail {

// Highest end of the PT_LOAD segments; 0 if two of them share a page or
// one doesn't fit the file
std::uint64_t reserved_size(const elf::ProgramHeader *headers, std::uint32_t count, std::uint32_t size);

void unmap_and_free(std::uintptr_t start, std::uintptr_t end);

// Where a module's constructors and destructors are (relocate finds them)
struct Arrays {
	elf::Address constructors = 0, constructors_size = 0;
	elf::Address destructors = 0, destructors_size = 0;
};

// Map the image's segments at base (reserved bytes), copy them, apply its
// relocations (imports bound to registered exports; unresolved names the
// one that isn't) and make what isn't writable read-only; false if it
// isn't acceptable
bool load_at(const std::uint8_t *image, std::uint32_t size, const elf::Header &header, std::uintptr_t base,
	std::uint32_t reserved, symbols::Unresolved &unresolved, Arrays &arrays);

} // namespace qos::module::detail
