#pragma once

// Paging (QKernel), classic 32-bit mode: 4KB pages, 32-bit entries, no PAE.
//
//   linear address = | directory index (10) | table index (10) | offset (12) |
//   CR3 -> page directory: 1024 entries, each covering 4MB with a page table
//          page table:     1024 entries, each mapping one 4KB page
//
// An entry holds the physical address of the page (or table) in its top
// 20 bits and flags in the low 12. A missing (not present) entry makes the
// CPU raise #PF (vector 14) with the address in CR2.
//
// Recursive mapping: the last page directory entry points to the page
// directory itself. Translating an address in the top 4MB then uses the
// directory as page table, so every page table is visible at
// PAGE_TABLES + index * PAGE_SIZE and the directory at PAGE_DIRECTORY,
// wherever they are in physical memory. That top 4MB can't be mapped.
//
// Several processors (no lock needed): map/unmap/translate work on the
// active space of the processor that calls them. A program's space is
// changed by one processor at a time: the boot processor while it loads
// or frees it, the program's AP while it runs (GROW_HEAP). The kernel's
// part is shared by every space, but its page tables all exist from the
// start, so mapping there only writes one table entry (one aligned store)
// and never a directory entry. Not covered: another processor's TLB keeps
// a page of the kernel's part that is unmapped (no shootdown yet: only the
// boot processor unmaps there, pages the APs don't use), and SCRATCH_PAGE
// is the boot processor's alone (create_space, ACPI).

#include "qos/qos.h"

#include <cstdint>

namespace qos::paging {

constexpr std::uint32_t PAGE_SIZE = 4096;
constexpr std::uint32_t ENTRIES = 1024;			// per directory / table
constexpr std::uint32_t TABLE_COVERS = PAGE_SIZE * ENTRIES;	// 4MB per page table

// Entry flags
constexpr std::uint32_t PRESENT = 1u << 0;
constexpr std::uint32_t WRITABLE = 1u << 1;
constexpr std::uint32_t USER = 1u << 2;		// accessible from ring 3
constexpr std::uint32_t WRITE_THROUGH = 1u << 3;	// PWT
constexpr std::uint32_t CACHE_DISABLE = 1u << 4;	// PCD: for device registers (MMIO)
// One of the bits the CPU leaves to the OS: the frame isn't owned by the
// address space (e.g. the trampoline page), so destroy_space() doesn't
// free it
constexpr std::uint32_t SHARED = 1u << 9;

// Address spaces. Every page directory shares the kernel's part: the first
// 4MB (kernel, low memory, video), the kernel area and the recursive entry.
// Their page tables exist from init() on and never change, so copying the
// directory entries into a new directory is enough to share them. Programs
// use [USER_START, USER_END).
constexpr std::uintptr_t KERNEL_LOW_END = 0x00400000;		// first page table
constexpr std::uintptr_t KERNEL_AREA_START = 0xE0000000;	// 4 static page tables:
constexpr std::uintptr_t KERNEL_AREA_END = 0xE1000000;		// stacks, modules, scratch page
constexpr std::uintptr_t MODULE_AREA_START = 0xE0800000;	// ring 0 modules (qos/kernel/module.h)
constexpr std::uintptr_t SCRATCH_PAGE = KERNEL_AREA_END - 0x1000;	// temporary kernel window
constexpr std::uintptr_t LAPIC_PAGE = SCRATCH_PAGE - 0x1000;		// the local APIC's registers (qos/kernel/apic.h)
constexpr std::uintptr_t IO_APIC_PAGE = SCRATCH_PAGE - 0x2000;		// the I/O APIC's registers
constexpr std::uintptr_t MODULE_AREA_END = IO_APIC_PAGE;
constexpr std::uintptr_t USER_START = KERNEL_LOW_END;
constexpr std::uintptr_t USER_END = KERNEL_AREA_START;

// Where the recursive mapping makes the tables visible
constexpr std::uintptr_t PAGE_TABLES = 0xFFC00000;	// page table i at + i * PAGE_SIZE
constexpr std::uintptr_t PAGE_DIRECTORY = 0xFFFFF000;	// = page table 1023
constexpr std::uint32_t RECURSIVE_ENTRY = ENTRIES - 1;

// CR0 bits
constexpr std::uint32_t CR0_WP = 1u << 16;	// enforce read-only pages in ring 0 too
constexpr std::uint32_t CR0_PG = 1u << 31;	// paging on

// Map the first 4MB 1:1 (linear = physical), load CR3 and turn paging on.
// QKernel's code and read-only data (__text_start .. __rodata_end) are
// mapped read-only, everything else writable; CR0.WP makes the CPU
// enforce that for the kernel as well.
QOS_CALL void init();

// Map the page containing virtual address page to the frame containing
// physical address frame, with flags (PRESENT is added). Creates the page
// table with a frame from qos::frames when needed. False if no frame is
// left or page is in the top 4MB (the recursive mapping).
QOS_CALL bool map(std::uintptr_t page, std::uintptr_t frame, std::uint32_t flags);

// Remove the mapping of the page containing virtual address page (the
// page table stays, even when it becomes empty)
QOS_CALL void unmap(std::uintptr_t page);

// Physical address that virtual address maps to; false if not mapped
QOS_CALL bool translate(std::uintptr_t address, std::uintptr_t &physical);

// Whether [address, address + length) lies entirely in the user range and
// every page of it is present and accessible from ring 3 (USER in both the
// directory and the table entry) in the active space. For checking
// pointers that programs hand to the kernel.
QOS_CALL bool user_readable(std::uintptr_t address, std::uint32_t length);

// The same, and every page is writable as well (for buffers the kernel or
// a module fills: with CR0.WP, writing a read-only page faults in ring 0 too)
QOS_CALL bool user_writable(std::uintptr_t address, std::uint32_t length);

// An address space: the physical address of its page directory (CR3).
// map/unmap/translate work on the active one.
using Space = std::uintptr_t;

// The kernel's own space (no user pages), active after init()
Space kernel_space();
Space active_space();

// New space: the kernel's part copied in, nothing in the user range;
// 0 if no frame is left
QOS_CALL Space create_space();

// Load CR3 with space
QOS_CALL void activate(Space space);

// Free every user page (except SHARED ones), the user page tables and the
// directory itself. Must not be the active space.
QOS_CALL void destroy_space(Space space);

std::uint32_t read_cr0();
std::uint32_t read_cr3();

} // namespace qos::paging
