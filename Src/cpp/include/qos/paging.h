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

std::uint32_t read_cr0();
std::uint32_t read_cr3();

} // namespace qos::paging
