#pragma once

// Memory shared between programs as a descriptor (memfd_create): a kind of
// open file (descriptors.h) whose contents are a block of QKernel's shared
// pages (TOKEN, MAP_PAGES with a token: qos/runtime/pages.h,
// Docs/SharedMemory.md). The descriptor keeps the block mapped where only
// it uses it (its home), so read, write, ftruncate and fstat work without
// a map of the program's; mmap maps the block once more, wherever the
// placement says.
#include "descriptors.h"

#include <cstdint>

namespace qos::posix::shared_memory {

extern const descriptors::Operations OPERATIONS;

// Where pages pages in a row are free below the heap (MAP_PAGES' range),
// taken until given back with release; 0: nowhere. A program that keeps
// that range itself (bin/linux) places them; by default libposix does.
using Place = std::uintptr_t (*)(std::uint32_t pages);
using Release = void (*)(std::uintptr_t start, std::uint32_t pages);
void set_placement(Place place, Release release);

// The token a program that maps fd's block needs (derived for it: the
// first to map it claims it), and the block's size in pages; false if fd
// isn't such a descriptor (SCM_RIGHTS)
bool token_for_another(int fd, std::uint32_t &token, std::uint32_t &pages);

// A new descriptor for a block another program gave a token for (pages:
// its size, as the giver said); -1 (errno) if the token doesn't map
int adopt(std::uint32_t token, std::uint32_t pages);

// mmap of such a descriptor: length bytes from offset (both within the
// block), read-only unless protection has PROT_WRITE; MAP_PRIVATE with
// PROT_WRITE a copy of the program's own. MAP_FAILED (errno) if not.
void *map(int fd, std::size_t length, int protection, int flags, off_t offset);

// munmap of a map from map: whether address is one (then it is gone)
bool unmap(std::uintptr_t address);

// ftruncate of such a descriptor
int resize(int fd, off_t length);

} // namespace qos::posix::shared_memory
