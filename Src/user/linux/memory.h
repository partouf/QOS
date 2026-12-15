// The Linux system calls for memory, and for the segment behind GS
#pragma once

#include <cstdint>

namespace linux_layer::memory {

// mmap2: new memory; no files yet (ENODEV), no chosen address (EINVAL) and
// nothing executable (EACCES)
std::int32_t map(std::uint32_t length, std::uint32_t protection, std::uint32_t flags, std::uint32_t descriptor);
std::int32_t unmap(std::uintptr_t address, std::uint32_t length);

// All of it, for the next program (exec)
void unmap_all();

// mprotect, of the program's own segments only (elf_file.cpp mapped them):
// QKernel refuses all other pages, this program's too
std::int32_t protect(std::uintptr_t address, std::uint32_t length, std::uint32_t protection);

// Linux's struct user_desc: a segment for GS (thread-local storage)
struct UserDescriptor {
	std::uint32_t entry_number;	// in the GDT; ANY_ENTRY: a free one, filled in
	std::uint32_t base;
	std::uint32_t limit;
	std::uint32_t flags;
};

// set_thread_area: the program loads entry_number * 8 + 3 into GS itself.
// QOS has one such entry per thread; its limit is always 4GB.
std::int32_t set_thread_area(UserDescriptor &descriptor);

// GS and the base behind it, for a copy of the program (children.cpp)
struct ThreadArea {
	std::uint32_t gs;
	std::uint32_t base;
};
ThreadArea thread_area();
void restore_thread_area(ThreadArea area);

// None: at the start of a program
void forget_thread_area();

} // namespace linux_layer::memory
