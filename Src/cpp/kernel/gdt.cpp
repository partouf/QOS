// QKernel's own GDTs and TSSs (see qos/kernel/gdt.h)
#include "qos/kernel/gdt.h"

#include <cstdint>

// Internal to this file
namespace qos::gdt::detail {

// Access byte: P(1) DPL(2) S(1) Type(4); flags: G(1) D/B(1) 0 AVL(1)
constexpr std::uint8_t ACCESS_KERNEL_CODE = 0b1001'1000;	// present, ring 0, code, execute only
constexpr std::uint8_t ACCESS_KERNEL_STACK = 0b1001'0110;	// present, ring 0, data, read/write, expand-down
constexpr std::uint8_t ACCESS_KERNEL_DATA = 0b1001'0010;	// present, ring 0, data, read/write
constexpr std::uint8_t ACCESS_USER_CODE = 0b1111'1010;		// present, ring 3, code, execute/read
constexpr std::uint8_t ACCESS_USER_DATA = 0b1111'0010;		// present, ring 3, data, read/write
constexpr std::uint8_t ACCESS_TSS = 0b1000'1001;		// present, ring 0, system, TSS (available; 32- or 64-bit by the mode)
constexpr std::uint8_t FLAGS_4K_32 = 0b1100;			// G = 4KB units, D/B = 32-bit
constexpr std::uint8_t FLAGS_4K_64 = 0b1010;			// G = 4KB units, L = 64-bit code (D/B 0)
constexpr std::uint8_t FLAGS_BYTE = 0b0000;			// G = bytes

// One 8-byte descriptor from its parts (limit: 20 bits, in units of G)
constexpr std::uint64_t descriptor(const std::uint32_t base, const std::uint32_t limit,
	const std::uint8_t access, const std::uint8_t flags)
{
	return (limit & 0xFFFFull)
		| (static_cast<std::uint64_t>(base & 0xFFFFFF) << 16)
		| (static_cast<std::uint64_t>(access) << 40)
		| (static_cast<std::uint64_t>(limit >> 16 & 0xF) << 48)
		| (static_cast<std::uint64_t>(flags) << 52)
		| (static_cast<std::uint64_t>(base >> 24) << 56);
}

struct [[gnu::packed]] Gdtr {
	std::uint16_t limit;
	std::uintptr_t base;	// LGDT reads 6 bytes in 32-bit code, 10 in 64-bit code
};

} // namespace qos::gdt::detail

using namespace qos::gdt::detail;

namespace qos::gdt {

QOS_CALL void prepare(Table &table, const std::uint32_t processor)
{
	table = Table{};
#if !defined(__x86_64__)
	table.tss.ss0 = KERNEL_STACK;	// (64-bit: no SS0, the CPU loads a null SS)
#endif
	table.tss.iomap_base = sizeof(Tss);	// no I/O permission bitmap
#if defined(__x86_64__)
	table.entries[KERNEL_CODE / 8] = descriptor(0, 0xFFFFF, ACCESS_KERNEL_CODE, FLAGS_4K_64);
#else
	table.entries[KERNEL_CODE / 8] = descriptor(0, 0xFFFFF, ACCESS_KERNEL_CODE, FLAGS_4K_32);
#endif
	table.entries[KERNEL_STACK / 8] = descriptor(0, 0x0008F, ACCESS_KERNEL_STACK, FLAGS_4K_32);	// bottom 0x90000
#if defined(__x86_64__)
	table.entries[KERNEL_CODE_32 / 8] = descriptor(0, 0xFFFFF, ACCESS_KERNEL_CODE, FLAGS_4K_32);
	table.entries[USER_CODE / 8] = descriptor(0, 0xFFFFF, ACCESS_USER_CODE, FLAGS_4K_64);
#else
	table.entries[USER_CODE / 8] = descriptor(0, 0xFFFFF, ACCESS_USER_CODE, FLAGS_4K_32);
#endif
	table.entries[KERNEL_DATA / 8] = descriptor(0, 0xFFFFF, ACCESS_KERNEL_DATA, FLAGS_4K_32);
	table.entries[USER_DATA / 8] = descriptor(0, 0xFFFFF, ACCESS_USER_DATA, FLAGS_4K_32);
	const auto tss = reinterpret_cast<std::uintptr_t>(&table.tss);
	table.entries[TSS / 8] = descriptor(static_cast<std::uint32_t>(tss), sizeof(Tss) - 1, ACCESS_TSS, FLAGS_BYTE);
#if defined(__x86_64__)
	table.entries[TSS / 8 + 1] = tss >> 32;	// a system descriptor's second half: the base's top 32 bits
#endif
	set_thread_base(table, 0);
	table.entries[PROCESSOR / 8] = descriptor(0, processor, ACCESS_KERNEL_DATA, FLAGS_BYTE);	// never loaded
}

QOS_CALL void set_thread_base(Table &table, const std::uint32_t base)
{
	table.entries[THREAD_DATA / 8] = descriptor(base, 0xFFFFF, ACCESS_USER_DATA, FLAGS_4K_32);
}

QOS_CALL void load(Table &table)
{
	const Gdtr gdtr{sizeof(table.entries) - 1, reinterpret_cast<std::uintptr_t>(table.entries)};
	asm volatile(
		"lgdt %0\n\t"
		// CS can only be reloaded by a far jump/return: push CS:EIP, retf
		"push %1\n\t"
		"push offset 1f\n\t"
#if defined(__x86_64__)
		"retfq\n"	// a plain retf pops 4-byte EIP and CS
#else
		"retf\n"
#endif
		"1:\n\t"
		"mov ds, %2\n\t"
		"mov es, %2\n\t"
		"mov fs, %2\n\t"
		"mov gs, %2\n\t"
		"mov ss, %3\n\t"
		"ltr %4"
		:
		: "m"(gdtr), "i"(KERNEL_CODE), "r"(static_cast<std::uint32_t>(KERNEL_DATA)),
		  "r"(static_cast<std::uint32_t>(KERNEL_STACK)), "r"(static_cast<std::uint16_t>(TSS))
		: "memory");
}

} // namespace qos::gdt
