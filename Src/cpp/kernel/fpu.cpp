// The floating point registers of programs (see qos/kernel/fpu.h)
#include "qos/kernel/fpu.h"
#include "qos/cpuid.h"

#include <cstdint>

namespace qos::fpu::detail {

constexpr std::uint32_t CR0_MP = 1u << 1;	// WAIT heeds TS
constexpr std::uint32_t CR0_EM = 1u << 2;	// no x87: its instructions raise #UD or #NM
constexpr std::uint32_t CR0_TS = 1u << 3;	// the next x87 or SSE instruction raises #NM
constexpr std::uint32_t CR0_NE = 1u << 5;	// x87 errors as #MF, not through the 8259
constexpr std::uint32_t CR4_OSFXSR = 1u << 9;	// SSE instructions allowed, its registers in fxsave
constexpr std::uint32_t CR4_OSXMMEXCPT = 1u << 10;	// SSE errors as #XM, not #UD

// What clean() loads: fxsave's image with the x87's control word at 0 (all
// errors masked, full precision) and MXCSR at 24 (all masked), the rest 0
// (its tag byte too: every register empty)
consteval State clean_image()
{
	State state{};
	state.bytes[0] = 0x7F;
	state.bytes[1] = 0x03;
	state.bytes[24] = 0x80;
	state.bytes[25] = 0x1F;
	return state;
}
constexpr State CLEAN = clean_image();

bool has_fxsr;	// the same on every processor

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
		std::uintptr_t cr4;
		asm volatile("mov %0, cr4" : "=r"(cr4));
		cr4 |= CR4_OSFXSR | (cpu.has_edx(cpuid::EDX_SSE) ? CR4_OSXMMEXCPT : 0);
		asm volatile("mov cr4, %0" : : "r"(cr4) : "memory");
	}
	clean();
}

QOS_CALL void save(State &state)
{
	if (has_fxsr) {
#if defined(__x86_64__)
		asm volatile("fxsave64 %0" : "=m"(state));	// XMM8..15 and the 64-bit pointers too
#else
		asm volatile("fxsave %0" : "=m"(state));
#endif
	} else {
		asm volatile("fnsave %0" : "=m"(state));
	}
}

QOS_CALL void restore(const State &state)
{
	asm volatile("fnclex");
	if (has_fxsr) {
#if defined(__x86_64__)
		asm volatile("fxrstor64 %0" : : "m"(state));
#else
		asm volatile("fxrstor %0" : : "m"(state));
#endif
	} else {
		asm volatile("frstor %0" : : "m"(state));
	}
}

QOS_CALL void clean()
{
	if (has_fxsr) {
		restore(CLEAN);
	} else {
		asm volatile("fninit");
	}
}

} // namespace qos::fpu
