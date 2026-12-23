#pragma once

// The interface of QKernel's module memory (Src/cpp/kernel/modules/memory_module.cpp):
// the kernel heap for modules (QKernel's side: qos/kernel/heap.h), and
// devices' memory mapped for them (qos/kernel/device_memory.h). Plain
// C++: it needs nothing from QOS. For modules only; every module links
// against Output/libmemory.so, and the module runtime (Src/cpp/module/)
// builds operator new and delete on it, so modules use std::string,
// std::vector and the like.

#include <cstdint>
#include <span>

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

// memory::map_device(address_low, address_high, size) -> where a device's
// memory (registers: a PCI BAR, ...) at that physical address is now
// mapped, uncached and writable, in the kernel area, for good; 0 if it is
// RAM, above 4GB (address_high not 0: not yet), empty or the window (32MB)
// is full. Reads and writes there go to the device: use volatile accesses
// of the width the device wants.
std::uintptr_t map_device(std::uint32_t address_low, std::uint32_t address_high, std::uint32_t size);

// memory::map_combining(address_low, address_high, size) -> the same for
// memory that is only filled (a picture): writes are gathered into 64 bytes
// before they go out, many times as fast, but may arrive in another order
// and only after a locked instruction or an access to uncached memory;
// reading is slow. Never for registers.
std::uintptr_t map_combining(std::uint32_t address_low, std::uint32_t address_high, std::uint32_t size);

// memory::allocate_dma(size) -> the address of size bytes (whole
// pages) of RAM whose frames follow each other physically, zeroed, in the
// kernel area, for good: for a device that wants one buffer bigger than a
// page (the RTL8139's receive ring); memory::physical of its start, plus
// the offset, is the physical address of any byte in it. 0 if there is no
// such run of frames
std::uintptr_t allocate_dma(std::uint32_t size);

// memory::physical(address) -> the physical address the kernel-area or heap
// address maps to (for a device that reads or writes memory itself, DMA:
// a block from allocate keeps its frames for good, but only a page at a
// time is contiguous); 0 if it isn't mapped
std::uint32_t physical(std::uintptr_t address);

// memory::free_frames() -> 4KB frames of RAM free now; usable_frames() ->
// those that were free when QKernel started (the RAM there is to use);
// free_low_frames() -> of the free ones, those below 4GB: devices, page
// tables and the kernel only get these, programs the others first.
// Open to programs.
std::uint32_t free_frames();
std::uint32_t free_low_frames();
std::uint32_t usable_frames();

// Held blocks (QKernel's side: qos/kernel/shared_pages.h): pages a module
// keeps for a program, the contents of a file of fs's memory layer (/tmp,
// Docs/FsLayers.md), known by a token that no program can map. The block
// lives until free_held, whatever happens to the program; its pages
// count against the DATA limit of owner (the program whose /tmp it is),
// with that program's heap. Its frames may lie above 4GB: the calls that
// make, read, write, shrink or free one are carried out on the boot
// processor (as a system call is: the caller's space active, so data and
// buffer may be the calling program's), a part of PART bytes per hand-over;
// the caller rests meanwhile. For modules only.
constexpr std::uint32_t PART = 64 * 1024;
constexpr std::uint32_t PAGE_SIZE = 4096;	// what held_pages and held_room count

// memory::make_held(owner) -> the token of a new, empty block
// charged to owner; 0 if memory runs out
std::uint32_t make_held(std::uint32_t owner);

// memory::write_held(token, offset, data) -> the bytes of data
// written at offset, the block grown with zeroed pages as needed: fewer (0
// too) when the calling program's DATA limit (its heap with owner's held
// pages) or the free frames stop it, as a full disk would; 0 for an
// unknown token
std::uint32_t write_held(std::uint32_t token, std::uint32_t offset, std::span<const char> data);

// memory::read_held(token, offset, buffer) -> the bytes read into
// buffer from offset, up to the block's last page (the caller knows how
// much of it is written); 0 for an unknown token
std::uint32_t read_held(std::uint32_t token, std::uint32_t offset, std::span<char> buffer);

// memory::shrink_held(token, size) -> whether the block now keeps
// only size bytes: the pages after them freed, the rest of the last zeroed
bool shrink_held(std::uint32_t token, std::uint32_t size);

// memory::free_held(token): the block, its frames and its token gone
void free_held(std::uint32_t token);

// memory::held_pages(owner) -> pages of the blocks charged to owner;
// memory::held_room(owner) -> pages the calling program may still add to
// them (its DATA limit less its heap and owner's held pages, at most the
// free frames)
std::uint32_t held_pages(std::uint32_t owner);
std::uint32_t held_room(std::uint32_t owner);

} // namespace memory
