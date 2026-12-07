#pragma once

// The interface of QKernel's module memory (Src/cpp/kernel/memory_module.cpp):
// the kernel heap for modules (QKernel's side: qos/kernel/heap.h). Plain
// C++: it needs nothing from QOS. For modules only; every module links
// against Output/libmemory.so, and the module runtime (Src/cpp/module/)
// builds operator new and delete on it, so modules use std::string,
// std::vector and the like.

#include <cstdint>

namespace memory {

// memory::allocate(size) -> the address of a block of at least size bytes,
// 16-byte aligned, in the kernel area (every address space has it); 0 if
// there is no memory left. (Exports return numbers: the address as one.)
std::uintptr_t allocate(std::uint32_t size);

// memory::free(block): give back a block from allocate (0: nothing)
void free(std::uintptr_t block);

// memory::used() -> bytes of the kernel heap in use (blocks with their
// 16-byte headers); memory::mapped() -> bytes it has mapped (it never
// gives pages back)
std::uint32_t used();
std::uint32_t mapped();

} // namespace memory
