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

// CR0 bits
constexpr std::uint32_t CR0_WP = 1u << 16;	// enforce read-only pages in ring 0 too
constexpr std::uint32_t CR0_PG = 1u << 31;	// paging on

// Map the first 4MB 1:1 (linear = physical), load CR3 and turn paging on.
// QKernel's code and read-only data (__text_start .. __rodata_end) are
// mapped read-only, everything else writable; CR0.WP makes the CPU
// enforce that for the kernel as well.
QOS_CALL void init();

std::uint32_t read_cr0();
std::uint32_t read_cr3();

} // namespace qos::paging
