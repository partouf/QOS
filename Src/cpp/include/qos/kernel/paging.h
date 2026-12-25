#pragma once

// Paging (QKernel): 4KB pages, in one of two modes, chosen when QKernel is
// built (-DQOS_PAE, tools/cxxflags.sh: PAE unless QOS_PAE=0 ./compile.sh or
// ./build.sh kernel):
//
// Classic 32-bit paging (QOS_PAE=0), 32-bit entries:
//   linear address = | directory index (10) | table index (10) | offset (12) |
//   CR3 -> page directory: 1024 entries, each covering 4MB with a page table
//          page table:     1024 entries, each mapping one 4KB page
//
// PAE (the default), 64-bit entries, with the no-execute bit (bit 63) when the CPU has
// NX (EFER.NXE is set then; NO_EXECUTE asks for it):
//   linear address = | pointer (2) | directory index (9) | table index (9) | offset (12) |
//   CR3 -> page directory pointer table (PDPT): 4 entries, one per 1GB
//          page directory: 512 entries, each covering 2MB with a page table
//          page table:     512 entries, each mapping one 4KB page
//
// The code sees the directories as one flat array of DIRECTORY_ENTRIES
// entries (1024, or 4 x 512), indexed by directory_index(address): the
// same walk in both modes, only the entry type and the sizes differ.
//
// An entry holds the physical address of the page (or table) from bit 12
// on and flags in the low 12 bits (and bit 63). A missing (not present)
// entry makes the CPU raise #PF (vector 14) with the address in CR2.
//
// Recursive mapping: the last DIRECTORIES entries of the last directory
// point to the directories themselves. Translating an address in the top
// DIRECTORIES x TABLE_COVERS (4MB, or 8MB with PAE) then uses the
// directories as page tables, so every page table is visible at
// PAGE_TABLES + index * PAGE_SIZE and the directories (one after another)
// at PAGE_DIRECTORY, wherever they are in physical memory. That top part
// can't be mapped.
//
// Long mode (QKernel in the 64-bit image, Docs/LongMode.md): PAE's tables
// with a fourth level above them, the PML4, and a PDPT of a whole page:
//   linear address = | sign (16) | PML4 (9) | PDPT (9) | directory (9) | table (9) | offset (12) |
//   CR3 -> PML4: entry 0 covers the low 512GB with the space's PDPT, whose
//          entries 0..3 are the low 4GB's four directories, as with PAE
// The recursive mapping is the PML4's last entry, pointing to the PML4
// itself (no directory entry is recursive, all of the low 4GB is usable):
// every table of the active space is then visible from PAGE_TABLES on, and
// since the low 4GB's directories are the first four, the same flat array
// of DIRECTORY_ENTRIES as with PAE is at PAGE_DIRECTORY. Physical memory is
// never mapped as a whole.
//   The flat array goes on past the low 4GB: directory_index(address) is
// address / 2MB for the whole lower half, its entries at PAGE_DIRECTORY and
// its tables at PAGE_TABLES as below 4GB, but a directory above 4GB exists
// only once the PML4 and PDPT entries over it do. Programs get that space
// too (HIGH_USER_START..HIGH_USER_END, Docs/LongMode.md): map() makes those
// entries for a user page there, and every lookup checks them first.
//
// Several processors (no lock needed): map/unmap/frame_at work on the
// active space of the processor that calls them. A program's space is
// changed by one processor at a time: the boot processor while it loads
// or frees it, the program's AP while it runs (GROW_HEAP). The kernel's
// part is shared by every space, but its page tables all exist from the
// start, so mapping there only writes one table entry (one aligned store)
// and never a directory entry (with PAE two stores, ordered so another
// processor never sees a present entry half written). Not covered: another processor's TLB keeps
// a page of the kernel's part that is unmapped (no shootdown yet: only the
// boot processor unmaps there, pages the APs don't use), and SCRATCH_PAGE
// is the boot processor's alone (create_space, ACPI).

#include "qos/qos.h"
#include "qos/kernel/frames.h"

#include <cstdint>

namespace qos::paging {

#if defined(__x86_64__)
constexpr bool LONG_MODE = true;
#else
constexpr bool LONG_MODE = false;
#endif

#ifdef QOS_PAE
constexpr bool PAE = true;
using Entry = std::uint64_t;
#else
constexpr bool PAE = false;
using Entry = std::uint32_t;
#endif

constexpr std::uint32_t PAGE_SIZE = 4096;
constexpr std::uint32_t ENTRIES = PAGE_SIZE / sizeof(Entry);	// per directory / table: 1024 or 512
constexpr std::uint32_t TABLE_COVERS = PAGE_SIZE * ENTRIES;	// per page table: 4MB or 2MB
constexpr std::uint32_t DIRECTORIES = PAE ? 4 : 1;
constexpr std::uint32_t DIRECTORY_ENTRIES = DIRECTORIES * ENTRIES;	// covering 4GB

// Entry flags
constexpr std::uint32_t PRESENT = 1u << 0;
constexpr std::uint32_t WRITABLE = 1u << 1;
constexpr std::uint32_t USER = 1u << 2;		// accessible from ring 3
constexpr std::uint32_t WRITE_THROUGH = 1u << 3;	// PWT
constexpr std::uint32_t CACHE_DISABLE = 1u << 4;	// PCD: for device registers (MMIO)
// The PAT bit: with the two above 0, entry 4 of the page attribute table,
// which init_attributes() makes write-combining: writes are gathered and go
// out 64 bytes at a time, reads aren't cached. For memory of a device that
// is only written to fill it (a picture), never for registers: writes may
// arrive in another order. Only in a page table (in a directory it means
// something else), and only if can_combine_writes().
constexpr std::uint32_t COMBINE_WRITES = 1u << 7;
// One of the bits the CPU leaves to the OS: the frame isn't owned by the
// address space (e.g. the trampoline page), so destroy_space() doesn't
// free it
constexpr std::uint32_t SHARED = 1u << 9;
// For map(): nothing on the page is executed. Becomes the entry's bit 63
// with PAE when the CPU has NX (no_execute()), and nothing otherwise.
constexpr std::uint32_t NO_EXECUTE = 1u << 10;

// For map(): a program asked for the page itself (program::map_pages), so it
// may change its protection. The last of the bits left to the OS.
constexpr std::uint32_t BY_PROGRAM = 1u << 11;

// Address spaces. Every page directory shares the kernel's part: the first
// 4MB (kernel, low memory, video), the kernel area and the recursive entry.
// Their page tables exist from init() on and never change, so copying the
// directory entries into a new directory is enough to share them. Programs
// use [USER_START, USER_END). In long mode the kernel's part is in the top
// 2GB instead (PML4 entry 511, which every space shares): the low 4MB at
// KERNEL_BASE, the kernel area at KERNEL_AREA_TOP + the 32-bit image's
// addresses (sign-extended 32-bit numbers, as QKernel's own addresses), so
// nothing of the kernel is below it (Docs/KernelAddressSpace.md).
#if defined(__x86_64__)
constexpr std::uintptr_t KERNEL_AREA_TOP = 0xFFFFFFFF00000000;
#else
constexpr std::uintptr_t KERNEL_AREA_TOP = 0;
#endif
constexpr std::uintptr_t KERNEL_LOW_END = 0x00400000;		// first page table
constexpr std::uintptr_t KERNEL_AREA_START = KERNEL_AREA_TOP + 0xE0000000;	// static page tables (112MB): stacks, modules,
constexpr std::uintptr_t KERNEL_AREA_END = KERNEL_AREA_TOP + 0xE7000000;		// scratch page, heap, RAM disk, device memory
constexpr std::uintptr_t MODULE_AREA_START = KERNEL_AREA_TOP + 0xE0800000;	// ring 0 modules (qos/kernel/module.h)
constexpr std::uintptr_t SCRATCH_PAGE = KERNEL_AREA_TOP + 0xE0FFF000;			// temporary kernel window
constexpr std::uintptr_t LAPIC_PAGE = SCRATCH_PAGE - 0x1000;		// the local APIC's registers (qos/kernel/apic.h)
constexpr std::uintptr_t IO_APIC_PAGE = SCRATCH_PAGE - 0x2000;		// the I/O APIC's registers
constexpr std::uintptr_t MODULE_AREA_END = IO_APIC_PAGE;
// The kernel heap (qos/kernel/heap.h): QKernel's and the modules' memory.
// In 32-bit code 32MB of the kernel area (its page tables static, as the
// kernel area's). In long mode the top 2GB's first GB above the low 4MB,
// 1020MB: its page tables are made as it grows (map()), in the directory
// under PML4 entry 511 that every space shares, so they need no copying
// (2026-12-20: 32MB held only about 26 TCP connections' 1MB receive rings).
#if defined(__x86_64__)
constexpr std::uintptr_t KERNEL_HEAP_START = 0xFFFFFFFF80400000;	// KERNEL_BASE + KERNEL_LOW_END (below)
constexpr std::uintptr_t KERNEL_HEAP_END = 0xFFFFFFFFC0000000;		// the end of that GB
#else
constexpr std::uintptr_t KERNEL_HEAP_START = SCRATCH_PAGE + 0x1000;
constexpr std::uintptr_t KERNEL_HEAP_END = KERNEL_AREA_TOP + 0xE3000000;
#endif
// The boot disk in memory (BootInfo::ram_disk_*), at most 32MB (65535
// sectors, the most a disk has)
constexpr std::uintptr_t RAM_DISK_START = KERNEL_AREA_TOP + 0xE3000000;
constexpr std::uintptr_t RAM_DISK_END = KERNEL_AREA_TOP + 0xE5000000;
// Devices' registers mapped for modules (qos/kernel/device_memory.h)
constexpr std::uintptr_t DEVICE_AREA_START = RAM_DISK_END;
constexpr std::uintptr_t DEVICE_AREA_END = KERNEL_AREA_END;
#if defined(__x86_64__)
// In long mode the low 4MB is only in the kernel's own space (QKernel sees
// it at KERNEL_BASE): programs have it, but for the first 64KB, which stay
// unmapped so that a null pointer faults (as Linux's mmap_min_addr)
constexpr std::uintptr_t USER_START = 0x10000;
#else
constexpr std::uintptr_t USER_START = KERNEL_LOW_END;
#endif
constexpr std::uintptr_t USER_END = 0xE0000000;	// where the kernel area is in the 32-bit image
#if defined(__x86_64__)
// In long mode programs have the space above 4GB as well, to the end of the
// lower half of the canonical addresses (PML4 entries 0..255; entry 0's
// PDPT from its fifth entry on): a second user range
constexpr std::uintptr_t HIGH_USER_START = 0x100000000;
constexpr std::uintptr_t HIGH_USER_END = 0x0000800000000000;
#endif

// Where QKernel runs: at KERNEL_BASE + where stage 2 loaded it, the low
// 4MB seen there too (qkernel.ld, the entry code: the same number). In
// long mode the top 2GB (Docs/KernelAddressSpace.md); in 32-bit code 0,
// at its own addresses.
#if defined(__x86_64__)
constexpr std::uintptr_t KERNEL_BASE = 0xFFFFFFFF80000000;
static_assert(KERNEL_HEAP_START == KERNEL_BASE + KERNEL_LOW_END && KERNEL_HEAP_END == KERNEL_BASE + (std::uintptr_t{1} << 30));
#else
constexpr std::uintptr_t KERNEL_BASE = 0;
#endif

// The frame of an address in QKernel's image (__text_start to __bss_end:
// its code, data and the tables in its .bss)
QOS_CALL frames::Frame image_frame(const void *address);

// Whether [address, address + length) lies in one user range
QOS_CALL bool is_user_range(std::uintptr_t address, std::uint64_t length);

// Where the recursive mapping makes the tables visible
#if defined(__x86_64__)
constexpr std::uint32_t PML4_ENTRIES = 512;
// the PML4's entry that points to the PML4: the one below the last, which
// is the top 2GB's (QKernel's, Docs/KernelAddressSpace.md)
constexpr std::uint32_t RECURSIVE_SLOT = PML4_ENTRIES - 2;
constexpr std::uint32_t RECURSIVE_FIRST = DIRECTORY_ENTRIES;	// no directory entry of the low 4GB is
constexpr std::uintptr_t PAGE_TABLES = 0xFFFFFF0000000000;		// page table i at + i * PAGE_SIZE
constexpr std::uintptr_t PAGE_DIRECTORY = 0xFFFFFF7F80000000;		// directory entries, the low 4GB's first
constexpr std::uintptr_t PAGE_DIRECTORY_POINTERS = 0xFFFFFF7FBFC00000;	// PDPT entries, the low 512GB's first
constexpr std::uintptr_t PAGE_MAP = 0xFFFFFF7FBFDFE000;		// the PML4's entries
static_assert(PAGE_TABLES == 0xFFFF000000000000 + (std::uintptr_t{RECURSIVE_SLOT} << 39)
	&& PAGE_DIRECTORY == PAGE_TABLES + (std::uintptr_t{RECURSIVE_SLOT} << 30)
	&& PAGE_DIRECTORY_POINTERS == PAGE_DIRECTORY + (std::uintptr_t{RECURSIVE_SLOT} << 21)
	&& PAGE_MAP == PAGE_DIRECTORY_POINTERS + (std::uintptr_t{RECURSIVE_SLOT} << 12));
#else
constexpr std::uint32_t RECURSIVE_FIRST = DIRECTORY_ENTRIES - DIRECTORIES;	// the directories' entries
constexpr std::uintptr_t PAGE_TABLES = 0u - DIRECTORY_ENTRIES * PAGE_SIZE;	// page table i at + i * PAGE_SIZE
constexpr std::uintptr_t PAGE_DIRECTORY = PAGE_TABLES + RECURSIVE_FIRST * PAGE_SIZE;	// all directories
static_assert(PAGE_TABLES == (PAE ? 0xFF800000 : 0xFFC00000) && PAGE_DIRECTORY == (PAE ? 0xFFFFC000 : 0xFFFFF000));
#endif

// Control register bits
constexpr std::uint32_t CR0_WP = 1u << 16;	// enforce read-only pages in ring 0 too
constexpr std::uint32_t CR0_PG = 1u << 31;	// paging on
constexpr std::uint32_t CR4_PAE = 1u << 5;

// Map the first 4MB 1:1 (linear = physical), load CR3 and turn paging on
// (with PAE: CR4.PAE first, and EFER.NXE when the CPU has NX). QKernel's
// code and read-only data (__text_start .. __rodata_end) are mapped
// read-only, everything else writable; CR0.WP makes the CPU enforce that
// for the kernel as well. Its read-only data, data and .bss are
// NO_EXECUTE.
QOS_CALL void init();

// On every processor, before anything is mapped with COMBINE_WRITES: the
// page attribute table must be the same on all of them
QOS_CALL void init_attributes();
// Whether the processor has such a table (all since 1999)
QOS_CALL bool can_combine_writes();

// What another processor sets before it turns paging on (the AP start
// block, qos/kernel/smp.h): the CR4 bits (CR4_PAE or 0), and the EFER bits
// (cpuid::EFER_NXE or 0; in long mode LME too)
QOS_CALL std::uint32_t cr4_bits();
QOS_CALL std::uint32_t efer_bits();

// Whether NO_EXECUTE takes effect (PAE and the CPU has NX)
QOS_CALL bool no_execute();

// Map the page containing virtual address page to frame, with flags (PRESENT
// is added). Creates the page table with a frame from qos::frames when needed (above
// 4GB, in long mode, also the PDPT and directory over it, for a USER page
// only). False if no frame is left, page is in the recursive mapping (from
// PAGE_TABLES on), or above 4GB outside HIGH_USER_START..HIGH_USER_END.
QOS_CALL bool map(std::uintptr_t page, frames::Frame frame, std::uint32_t flags);

// Take write access from the page containing virtual address page, if it
// is mapped (its other flags, NO_EXECUTE among them, stay)
QOS_CALL void make_read_only(std::uintptr_t page);

// Whether the page containing virtual address page is mapped with flags
// (those kept in the entry: not NO_EXECUTE)
QOS_CALL bool has_flags(std::uintptr_t page, std::uint32_t flags);

// Whether the page containing virtual address page is mapped and may be executed
QOS_CALL bool is_executable(std::uintptr_t page);

// Remove the mapping of the page containing virtual address page (the
// page table stays, even when it becomes empty)
QOS_CALL void unmap(std::uintptr_t page);

// The frame the page containing virtual address is mapped to; NONE if it
// isn't mapped
QOS_CALL frames::Frame frame_at(std::uintptr_t address);
// Whether it is mapped (also one to frame 0, as low memory is)
QOS_CALL bool is_mapped(std::uintptr_t address);

// Whether [address, address + length) lies entirely in the user range and
// every page of it is present and accessible from ring 3 (USER in both the
// directory and the table entry) in the active space. For checking
// pointers that programs hand to the kernel.
QOS_CALL bool user_readable(std::uintptr_t address, std::uint32_t length);

// The same, and every page is writable as well (for buffers the kernel or
// a module fills: with CR0.WP, writing a read-only page faults in ring 0 too)
QOS_CALL bool user_writable(std::uintptr_t address, std::uint32_t length);

// An address space: what CR3 holds, the physical address of its page
// directory (with PAE: of its PDPT, always a low frame: CR3 has 32 bits;
// in long mode: of its PML4, a low frame too).
// map/unmap/frame_at work on the
// active one.
using Space = std::uintptr_t;

// The kernel's own space (no user pages), active after init()
Space kernel_space();
Space active_space();

// New space: the kernel's part copied in, nothing in the user range;
// 0 if no frame is left
QOS_CALL Space create_space();

// The user pages of the active space: how many are its own, and how many
// are SHARED (not its to free: libraries' code, the trampolines)
struct UserPages {
	std::uint32_t own;
	std::uint32_t shared;
};
QOS_CALL UserPages count_user_pages();

// Into the new, empty space copy: every user page of the active space, with
// its flags, its contents in a frame of copy's own, or SHARED the same
// frame. False if no frames are left (destroy_space frees what is there).
// On the boot processor (the scratch page), and nothing may change the
// active space meanwhile.
// Pages both writable and executable (qos/kernel/writable_code.h) are only
// writable in the copy unless keeps_writable_code.
QOS_CALL bool copy_user_pages(Space copy, bool keeps_writable_code);

// Load CR3 with space
QOS_CALL void activate(Space space);

// Free every user page (except SHARED ones), the user page tables and the
// directories (and PDPT, and PML4) themselves. Must not be the active space.
QOS_CALL void destroy_space(Space space);

// The user pages mapped in space within [start, end): its own, and SHARED
// ones (a library's read-only pages, the trampolines). Only reads; walks
// the space through its own recursive mapping (activated for the walk, the
// active space again after).
struct PageCounts {
	std::uint32_t own;
	std::uint32_t shared;
};
QOS_CALL PageCounts count_user_pages(Space space, std::uintptr_t start, std::uintptr_t end);

// visit(page, frame, flags, context) for each present page in space,
// lowest address first: the kernel's part and the program's, not the
// recursive mapping. flags as map() takes them (NO_EXECUTE from the NX bit;
// the accessed and dirty bits the CPU sets left out). Only reads; space is
// activated for the walk (the active space again after), so visit may not
// rely on what only the active space maps.
using VisitPage = void (*)(std::uintptr_t page, frames::Frame frame, std::uint32_t flags, void *context);
QOS_CALL void for_each_page(Space space, VisitPage visit, void *context);

std::uintptr_t read_cr0();
std::uintptr_t read_cr3();

} // namespace qos::paging
