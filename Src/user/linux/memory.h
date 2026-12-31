// The Linux system calls for memory, and for the thread base (the segment
// behind GS in a 32-bit program, FS's base in a 64-bit one)
#pragma once

#include "qos/abi/syscall.h"

#include <cstdint>

namespace linux_layer::memory {

// The pages a program maps itself (QKernel's MAP_PAGES ranges): below the
// heap (up to PAGES_END), and in a 64-bit program above 4GB (HIGH_START to
// HIGH_END, where free_pages looks first): the Linux program's segments and
// its interpreter's (elf_file.cpp), and what mmap puts there; never this
// layer's own. In the 32-bit image this layer lies below the heap too; in
// the 64-bit one far away, at 0x7F0000000000 with its heap after it
// (CMakeLists.txt, Docs/KernelAddressSpace.md): the Linux program has the
// low range up to the threads' stacks (QKernel's program::THREAD_STACKS_START,
// for a program whose heap is above 4GB) and above 4GB what lies below it.
#if defined(__x86_64__)
constexpr std::uintptr_t PAGES_END = 0xC0000000;
constexpr std::uintptr_t HIGH_START = 0x100000000;	// qos/kernel/paging.h's HIGH_USER_START
constexpr std::uintptr_t HIGH_END = 0x7F0000000000;	// where this layer is linked
#else
constexpr std::uintptr_t PAGES_END = 0x10000000;
#endif
// Whether [start, start + bytes) lies in one of those ranges
bool is_page_area(std::uintptr_t start, std::uint64_t bytes);
bool take_pages(std::uintptr_t start, std::uint32_t count);	// zeroed and writable; all or none
std::uintptr_t free_pages(std::uint32_t count);	// where count pages in a row are free; 0: nowhere
void give_back_pages(std::uintptr_t start, std::uint32_t count);	// those of them taken
void give_back_all();	// every page taken for the program (an exec)
// Rights for count pages from start, a page's, all from take_pages
// (QKernel's PROTECT_PAGES), kept so that remap gives moved pages the same;
// false if refused
bool set_rights(std::uintptr_t start, std::uint32_t count, qos::syscall::Protection protection);
// Whether the Linux program is signed to have memory writable and
// executable at once (signatures.h): then map() takes private mappings
// only from signed files
void set_may_write_code(bool may);
// libposix's shared memory (memfd_create) placed in that range by this
// layer, beside the program's pages; once, before the program starts
void place_shared_memory();

// mmap (mmap2: offset in pages, made bytes by the caller). New memory in
// the heap, unless it needs the pages below it: a file's contents (read
// into them: a private copy; MAP_SHARED only read-only), a chosen
// address (MAP_FIXED: what was there of the program's goes first), or
// code (PROT_EXEC; writable as well only in a program signed for it, and
// not a file's); /dev/fb0 and fb1 as framebuffer.h says
std::intptr_t map(std::uintptr_t address, std::uintptr_t length, std::uint32_t protection, std::uint32_t flags,
	std::int32_t descriptor, std::uint64_t offset);
std::int32_t unmap(std::uintptr_t address, std::uintptr_t length);

// mremap: the mapping at address (old_length bytes) made new_length long,
// in place where it shrinks or stays as long (unless MREMAP_MAYMOVE with
// MREMAP_FIXED or MREMAP_DONTUNMAP), else (MREMAP_MAYMOVE) moved: QOS moves
// no pages, so new ones are taken where there is room or at new_address
// (MREMAP_FIXED: what was there goes first), what was in the old ones
// copied in, with their rights; the old ones then go, unless
// MREMAP_DONTUNMAP (they stay as they are, as a file's mapping does on
// Linux). Growing in place: ENOMEM.
std::intptr_t remap(std::uintptr_t address, std::uintptr_t old_length, std::uintptr_t new_length, std::uint32_t flags,
	std::uintptr_t new_address);

// mincore: a byte per page of [address, address + length) into into, 1
// if it is there; ENOMEM if one isn't mapped at all: below the user range
// (QOS's: 64KB in a 64-bit program), or in the pages this layer places and
// not taken. Reserved pages without memory: 0; the heap's and what this
// layer doesn't place (the stack, the libraries): 1.
std::int32_t residence(std::uintptr_t address, std::uintptr_t length, unsigned char *into);

// madvise. MADV_DONTNEED zeroes the program's own anonymous memory (the
// frames stay): Go hands such memory out again without clearing it. Files'
// copies stay as they are, also what was written to them (Linux reads the
// file again), as do shared memory, the stack and what isn't mapped; EINVAL
// if read only pages can't be cleared (with threads). Other advice: nothing
// to do.
std::int32_t advise(std::uintptr_t address, std::uintptr_t length, std::uint32_t advice);

// [start, start + length), taken with take_pages or mapped, isn't anonymous
// memory: a file's, or shared (advise)
void note_not_anonymous(std::uintptr_t start, std::uintptr_t length);

// All of it, for the next program (exec)
void unmap_all();

// mprotect, of the pages below the heap (elf_file.cpp's and mmap's there;
// not once the program has threads: QKernel then refuses, as there is no
// TLB shootdown). PROT_NONE is read only (QOS has no pages without rights).
// The heap's pages stay readable and writable: anything but PROT_EXEC is
// accepted for them (glibc's thread stacks ask; a guard page isn't kept).
// Writable and executable: in a program signed for it, also with threads;
// a reservation's pages then come when first touched (V8: 512MB).
std::int32_t protect(std::uintptr_t address, std::uintptr_t length, std::uint32_t protection);

#if defined(__x86_64__)
// arch_prctl: ARCH_SET_FS and ARCH_GET_FS (its thread-local storage, set as
// the system call ends: leave_to_program); else EINVAL
std::int32_t control_thread_base(std::uint32_t code, std::uintptr_t address);
#else
// Linux's struct user_desc: a segment for GS (thread-local storage)
struct UserDescriptor {
	std::uint32_t entry_number;	// in the GDT; ANY_ENTRY: a free one, filled in
	std::uint32_t base;
	std::uint32_t limit;
	std::uint32_t flags;
};

// set_thread_area: the program loads entry_number * 8 + 3 into GS itself.
// QOS has one such entry per thread; its limit is always 4GB. The base is
// set as the system call ends (leave_to_program).
std::int32_t set_thread_area(UserDescriptor &descriptor);
#endif

// GS (in 64-bit only FS's base) and its base switch between the
// program's and this layer's own (its
// thread-local storage: errno, the C library's locks) wherever one hands
// over to the other: enter_own() first thing in each system call, before
// anything refers to a thread-local variable, leave_to_program() last
// (system_calls.cpp), and around a signal handler the other way round
// (process.cpp)
void enter_own();
void leave_to_program();

// None for the program: at its start, with this layer's own GS
void forget_thread_area();

} // namespace linux_layer::memory
