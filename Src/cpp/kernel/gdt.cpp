// QKernel's own GDT and TSS (see qos/kernel/gdt.h)
#include "qos/kernel/gdt.h"
#include "qos/kernel/cpu.h"

#include <cstdint>

// Internal to this file
namespace qos::gdt::detail {

// Access byte: P(1) DPL(2) S(1) Type(4); flags: G(1) D/B(1) 0 AVL(1)
constexpr std::uint8_t ACCESS_KERNEL_CODE = 0b1001'1000;	// present, ring 0, code, execute only
constexpr std::uint8_t ACCESS_KERNEL_STACK = 0b1001'0110;	// present, ring 0, data, read/write, expand-down
constexpr std::uint8_t ACCESS_KERNEL_DATA = 0b1001'0010;	// present, ring 0, data, read/write
constexpr std::uint8_t ACCESS_USER_CODE = 0b1111'1010;		// present, ring 3, code, execute/read
constexpr std::uint8_t ACCESS_USER_DATA = 0b1111'0010;		// present, ring 3, data, read/write
constexpr std::uint8_t ACCESS_TSS = 0b1000'1001;		// present, ring 0, system, 32-bit TSS (available)
constexpr std::uint8_t FLAGS_4K_32 = 0b1100;			// G = 4KB units, D/B = 32-bit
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
static_assert(TSS_COUNT == cpu::MAX_CPUS);

// Writable, not .rodata: the CPU itself writes to both (accessed bits in
// the descriptors, the busy bit of the TSS descriptor). The TSS is zero
// (.bss) until init() sets the fields that matter; the table is
// constant-initialised (.data). Neither has a constructor.
Tss tss[TSS_COUNT];

alignas(8) std::uint64_t entries[TSS / 8 + TSS_COUNT] = {
	0,								// 0x00 null
	descriptor(0, 0xFFFFF, ACCESS_KERNEL_CODE, FLAGS_4K_32),	// 0x08
	descriptor(0, 0x0008F, ACCESS_KERNEL_STACK, FLAGS_4K_32),	// 0x10 bottom 0x90000
	descriptor(0, 0xFFFFF, ACCESS_USER_CODE, FLAGS_4K_32),		// 0x18
	descriptor(0, 0xFFFFF, ACCESS_KERNEL_DATA, FLAGS_4K_32),	// 0x20
	descriptor(0, 0xFFFFF, ACCESS_USER_DATA, FLAGS_4K_32),		// 0x28
	// 0x30 ...: one TSS per processor, filled in by init()
};

struct [[gnu::packed]] Gdtr {
	std::uint16_t limit;
	std::uint32_t base;
};

} // namespace qos::gdt::detail

using namespace qos::gdt::detail;

namespace qos::gdt {

QOS_CALL void init()
{
	for (std::uint32_t cpu = 0; cpu < TSS_COUNT; ++cpu) {
		tss[cpu].ss0 = KERNEL_STACK;
		tss[cpu].iomap_base = sizeof(Tss);	// no I/O permission bitmap
		entries[TSS / 8 + cpu] = descriptor(reinterpret_cast<std::uintptr_t>(&tss[cpu]), sizeof(Tss) - 1, ACCESS_TSS, FLAGS_BYTE);
	}

	const Gdtr gdtr{sizeof(entries) - 1, reinterpret_cast<std::uintptr_t>(entries)};
	asm volatile(
		"lgdt %0\n\t"
		// CS can only be reloaded by a far jump/return: push CS:EIP, retf
		"push %1\n\t"
		"push offset 1f\n\t"
		"retf\n"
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

QOS_CALL void load_task_register(const std::uint32_t cpu)
{
	asm volatile("ltr %0" : : "r"(static_cast<std::uint16_t>(TSS + 8 * cpu)) : "memory");
}

QOS_CALL void set_kernel_stack(const std::uint32_t cpu, const std::uintptr_t top)
{
	tss[cpu].esp0 = top;
}

} // namespace qos::gdt
