// The floating point registers of programs (see qos/kernel/fpu.h)
#include "qos/kernel/fpu.h"
#include "qos/cpuid.h"
#include "qos/kernel/heap.h"

#include <cpuid.h>
#include <cstdint>
#include <cstring>

namespace qos::fpu::detail {

constexpr std::uint32_t CR0_MP = 1u << 1;	// WAIT heeds TS
constexpr std::uint32_t CR0_EM = 1u << 2;	// no x87: its instructions raise #UD or #NM
constexpr std::uint32_t CR0_TS = 1u << 3;	// the next x87 or SSE instruction raises #NM
constexpr std::uint32_t CR0_NE = 1u << 5;	// x87 errors as #MF, not through the 8259
constexpr std::uint32_t CR4_OSFXSR = 1u << 9;	// SSE instructions allowed, its registers in fxsave
constexpr std::uint32_t CR4_OSXMMEXCPT = 1u << 10;	// SSE errors as #XM, not #UD
constexpr std::uint32_t CR4_OSXSAVE = 1u << 18;	// xsave and XCR0; CPUID says so to programs

// XCR0's parts. AVX-512 is three more (0xE0): with them in WANTED the rest
// follows, the size of a State too.
constexpr std::uint32_t PART_X87 = 1u << 0;
constexpr std::uint32_t PART_SSE = 1u << 1;
constexpr std::uint32_t PART_AVX = 1u << 2;
constexpr std::uint32_t WANTED = PART_X87 | PART_SSE | PART_AVX;
constexpr std::uint32_t XSAVE_LEAF = 13;	// CPUID's: EAX the parts there are, EBX the size of those on

constexpr std::uint32_t FXSAVE_SIZE = 512;
constexpr std::uint32_t ALIGNMENT = 64;	// xsave's (fxsave's is 16)

// What clean() loads: fxsave's image with the x87's control word at 0 (all
// errors masked, full precision) and MXCSR at 24 (all masked), the rest 0
// (its tag byte too: every register empty); behind it xsave's header, 0:
// every part as after a reset
struct alignas(ALIGNMENT) CleanImage {
	std::uint8_t bytes[FXSAVE_SIZE + 64];
};
consteval CleanImage clean_image()
{
	CleanImage image{};
	image.bytes[0] = 0x7F;
	image.bytes[1] = 0x03;
	image.bytes[24] = 0x80;
	image.bytes[25] = 0x1F;
	return image;
}
constexpr CleanImage CLEAN = clean_image();

// The same on every processor
bool has_fxsr;
std::uint32_t parts;	// on in XCR0; 0: no xsave
std::uint32_t state_size;

void set_cr4(const std::uint32_t bits)
{
	std::uintptr_t cr4;	// control registers are 64 bits in 64-bit code
	asm volatile("mov %0, cr4" : "=r"(cr4));
	asm volatile("mov cr4, %0" : : "r"(cr4 | bits) : "memory");
}

#if defined(__x86_64__)
void set_xcr0(const std::uint32_t value)
{
	asm volatile("xsetbv" : : "c"(0), "a"(value), "d"(0) : "memory");
}

// Without AVX xsave keeps nothing that fxsave doesn't
std::uint32_t switch_on_parts(const cpuid::Features &cpu)
{
	if (!cpu.has_ecx(cpuid::ECX_XSAVE) || !cpu.has_ecx(cpuid::ECX_AVX) || cpu.max_leaf < XSAVE_LEAF) {
		return 0;
	}
	std::uint32_t supported, size, unused_ecx, unused_edx;
	__cpuid_count(XSAVE_LEAF, 0, supported, size, unused_ecx, unused_edx);
	if ((supported & WANTED) != WANTED) {
		return 0;
	}
	set_cr4(CR4_OSXSAVE);
	set_xcr0(WANTED);
	__cpuid_count(XSAVE_LEAF, 0, supported, size, unused_ecx, unused_edx);
	state_size = size;
	return WANTED;
}
#else
std::uint32_t switch_on_parts(const cpuid::Features &)
{
	return 0;
}
#endif

} // namespace qos::fpu::detail

using namespace qos::fpu::detail;

namespace qos::fpu {

QOS_CALL void init()
{
	const auto cpu = cpuid::detect();
	std::uintptr_t cr0;	// control registers are 64 bits in 64-bit code
	asm volatile("mov %0, cr0" : "=r"(cr0));
	cr0 = (cr0 & ~(CR0_EM | CR0_TS)) | CR0_MP | CR0_NE;
	asm volatile("mov cr0, %0" : : "r"(cr0) : "memory");
	has_fxsr = cpu.has_edx(cpuid::EDX_FXSR);
	if (has_fxsr) {
		set_cr4(CR4_OSFXSR | (cpu.has_edx(cpuid::EDX_SSE) ? CR4_OSXMMEXCPT : 0));
	}
	parts = switch_on_parts(cpu);
	if (parts == 0) {
		state_size = FXSAVE_SIZE;	// fnsave's 108 fit in it
	}
	clean();
}

QOS_CALL State *make_state()
{
	auto *const memory = heap::allocate(state_size + ALIGNMENT);
	if (memory == nullptr) {
		return nullptr;
	}
	auto *const state = reinterpret_cast<void *>((reinterpret_cast<std::uintptr_t>(memory) + ALIGNMENT - 1) & ~std::uintptr_t{ALIGNMENT - 1});
	std::memset(state, 0, state_size);	// xrstor refuses a header with anything in its reserved bytes, which xsave leaves
	return static_cast<State *>(state);
}

QOS_CALL void save(State &state)
{
#if defined(__x86_64__)
	if (parts != 0) {
		asm volatile("xsave64 [%0]" : : "r"(&state), "a"(parts), "d"(0) : "memory");
	} else {
		asm volatile("fxsave64 [%0]" : : "r"(&state) : "memory");	// XMM8..15 and the 64-bit pointers too
	}
#else
	if (has_fxsr) {
		asm volatile("fxsave [%0]" : : "r"(&state) : "memory");
	} else {
		asm volatile("fnsave [%0]" : : "r"(&state) : "memory");
	}
#endif
}

QOS_CALL void restore(const State &state)
{
	asm volatile("fnclex");
#if defined(__x86_64__)
	if (parts != 0) {
		asm volatile("xrstor64 [%0]" : : "r"(&state), "a"(parts), "d"(0) : "memory");
	} else {
		asm volatile("fxrstor64 [%0]" : : "r"(&state) : "memory");
	}
#else
	if (has_fxsr) {
		asm volatile("fxrstor [%0]" : : "r"(&state) : "memory");
	} else {
		asm volatile("frstor [%0]" : : "r"(&state) : "memory");
	}
#endif
}

QOS_CALL void clean()
{
	if (has_fxsr) {
		restore(reinterpret_cast<const State &>(CLEAN));
	} else {
		asm volatile("fninit");
	}
}

} // namespace qos::fpu
