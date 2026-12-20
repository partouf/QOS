#pragma once

// QKernel's own GDT and TSS (Src/cpp/kernel/processors/gdt.cpp), one of each per
// processor (in its cpu::Cpu): each needs its own ESP0, and a TSS in use is
// marked busy. The selectors are the same on all of them.
//
// Selectors (the kernel ones keep the numbers stage 1's GDT gave them):
//   0x08  kernel code   base 0, 4GB, execute only   DPL 0
//   0x10  kernel stack  expand-down, bottom 0x90000 DPL 0
//   0x18  user code     base 0, 4GB, execute/read   DPL 3
//   0x20  kernel data   base 0, 4GB, read/write     DPL 0
//   0x28  user data     base 0, 4GB, read/write     DPL 3 (also the user stack)
//   0x30  the processor's TSS
//   0x38  user data     from the running thread's base (SET_THREAD_BASE), 4GB  DPL 3 (for GS)
//   0x40  no segment: its limit is the processor's number (processor_number)
// User segments are flat: paging (the user bit in the page tables)
// decides what ring 3 may touch. A selector used from ring 3 has its RPL
// (low two bits) set to 3: USER_CODE | 3 and so on.
//
// The TSS tells the CPU which stack to switch to (SS0:ESP0) when ring 3
// code is interrupted; set_kernel_stack() fills that in, per processor.

#include "qos/qos.h"

#include <cstdint>

namespace qos::gdt {

constexpr std::uint16_t KERNEL_CODE = 0x08;
constexpr std::uint16_t KERNEL_STACK = 0x10;
constexpr std::uint16_t USER_CODE = 0x18;
constexpr std::uint16_t KERNEL_DATA = 0x20;
constexpr std::uint16_t USER_DATA = 0x28;
constexpr std::uint16_t THREAD_DATA = 0x38;
constexpr std::uint16_t PROCESSOR = 0x40;
constexpr std::uint16_t RPL_USER = 3;

#if defined(__x86_64__)
// The 64-bit image (Docs/LongMode.md): the same selectors, KERNEL_CODE and
// USER_CODE 64-bit segments (L: that image runs only 64-bit programs), the
// TSS's descriptor 16 bytes, at the end.
constexpr std::uint16_t TSS = 0x48;
// 32-bit kernel code, only for the APs' way through protected mode into long
// mode (Src/Root/ap_start.asm)
constexpr std::uint16_t KERNEL_CODE_32 = 0x58;
constexpr std::uint32_t ENTRIES = KERNEL_CODE_32 / 8 + 1;

// 64-bit TSS: only RSP0 matters here (no hardware task switching in long
// mode); iomap_base = sizeof(Tss) means "no I/O permission bitmap".
struct [[gnu::packed]] Tss {
	std::uint32_t reserved0;
	std::uint64_t rsp0, rsp1, rsp2;
	std::uint64_t reserved1;
	std::uint64_t ist[7];		// stacks of their own for chosen vectors (the gate's IST field)
	std::uint64_t reserved2;
	std::uint16_t reserved3;
	std::uint16_t iomap_base;
};
static_assert(sizeof(Tss) == 104);
#else
constexpr std::uint16_t TSS = 0x30;
constexpr std::uint32_t ENTRIES = PROCESSOR / 8 + 1;

// 32-bit TSS. Only SS0/ESP0 matter here (no hardware task switching);
// iomap_base = sizeof(Tss) means "no I/O permission bitmap".
struct [[gnu::packed]] Tss {
	std::uint32_t link;
	std::uint32_t esp0;
	std::uint32_t ss0;
	std::uint32_t esp1, ss1, esp2, ss2;
	std::uint32_t cr3, eip, eflags;
	std::uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
	std::uint32_t es, cs, ss, ds, fs, gs;
	std::uint32_t ldt;
	std::uint16_t trap;
	std::uint16_t iomap_base;
};
static_assert(sizeof(Tss) == 104);
#endif

// Stays where it is once loaded, and writable: the CPU itself writes to it
// (accessed bits in the descriptors, the TSS descriptor's busy bit)
struct Table {
	alignas(8) std::uint64_t entries[ENTRIES];
	Tss tss;
};

// Fill in the table of the processor with this number (cpu::Cpu::number)
QOS_CALL void prepare(Table &table, std::uint32_t processor);

// On the processor it is for: use it (the GDT, every segment register and
// the task register). An AP starts with the boot processor's (smp).
QOS_CALL void load(Table &table);

// THREAD_DATA's base from now on. A segment register that holds it goes on
// with the old one until it is loaded again.
QOS_CALL void set_thread_base(Table &table, std::uint32_t base);

// The number of the processor that calls it, from the GDT it uses: no memory
// shared with others and no APIC, so also quick in a virtual machine, where
// reading the APIC leaves it. NO_PROCESSOR while the GDT isn't one of ours
// (early in the boot); an AP has the boot processor's until load().
constexpr std::uint32_t NO_PROCESSOR = 0xFFFFFFFF;
inline std::uint32_t processor_number()
{
	std::uint32_t number = NO_PROCESSOR;
	asm volatile("lsl %0, %1" : "+r"(number) : "r"(std::uint32_t{PROCESSOR}) : "cc");	// unchanged if there is no such entry
	return number;
}

// The kernel stack (top) a processor switches to when ring 3 is interrupted
#if defined(__x86_64__)
inline void set_kernel_stack(Table &table, const std::uintptr_t top) { table.tss.rsp0 = top; }
#else
inline void set_kernel_stack(Table &table, const std::uintptr_t top) { table.tss.esp0 = top; }
#endif

} // namespace qos::gdt
