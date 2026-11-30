#pragma once

// QKernel's own GDT and TSS (Src/cpp/kernel/gdt.cpp).
//
// Selectors (the kernel ones keep the numbers stage 1's GDT gave them):
//   0x08  kernel code   base 0, 4GB, execute only   DPL 0
//   0x10  kernel stack  expand-down, bottom 0x90000 DPL 0
//   0x18  user code     base 0, 4GB, execute/read   DPL 3
//   0x20  kernel data   base 0, 4GB, read/write     DPL 0
//   0x28  user data     base 0, 4GB, read/write     DPL 3 (also the user stack)
//   0x30  TSS
// User segments are flat: paging (the user bit in the page tables)
// decides what ring 3 may touch. A selector used from ring 3 has its RPL
// (low two bits) set to 3: USER_CODE | 3 and so on.
//
// The TSS tells the CPU which stack to switch to (SS0:ESP0) when ring 3
// code is interrupted; set_kernel_stack() fills that in.

#include "qos/qos.h"

#include <cstdint>

namespace qos::gdt {

constexpr std::uint16_t KERNEL_CODE = 0x08;
constexpr std::uint16_t KERNEL_STACK = 0x10;
constexpr std::uint16_t USER_CODE = 0x18;
constexpr std::uint16_t KERNEL_DATA = 0x20;
constexpr std::uint16_t USER_DATA = 0x28;
constexpr std::uint16_t TSS = 0x30;
constexpr std::uint16_t RPL_USER = 3;

// Load the GDT, reload every segment register and load the TSS
QOS_CALL void init();

// Kernel stack (top) the CPU switches to when ring 3 is interrupted
QOS_CALL void set_kernel_stack(std::uintptr_t top);

} // namespace qos::gdt
