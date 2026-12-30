#pragma once

// CPUID feature detection
//
//   const auto cpu = qos::cpuid::detect();
//   if (cpu.has_edx(qos::cpuid::EDX_PAE)) ...
//
// Every word stays 0 when CPUID or a leaf is not available, so feature
// tests simply report "not present" on older CPUs.

#include "qos/qos.h"

#include <cstdint>

namespace qos::cpuid {

// Leaf 1, EDX
constexpr std::uint32_t EDX_FPU = 1u << 0;
constexpr std::uint32_t EDX_PSE = 1u << 3;	// 4MB pages
constexpr std::uint32_t EDX_TSC = 1u << 4;
constexpr std::uint32_t EDX_MSR = 1u << 5;	// RDMSR / WRMSR
constexpr std::uint32_t EDX_PAE = 1u << 6;	// physical address extension (64bit page entries)
constexpr std::uint32_t EDX_APIC = 1u << 9;
constexpr std::uint32_t EDX_PGE = 1u << 13;	// global pages
constexpr std::uint32_t EDX_PAT = 1u << 16;
constexpr std::uint32_t EDX_PSE36 = 1u << 17;
constexpr std::uint32_t EDX_FXSR = 1u << 24;	// fxsave, fxrstor
constexpr std::uint32_t EDX_SSE = 1u << 25;

// Leaf 1, ECX
constexpr std::uint32_t ECX_SSE42 = 1u << 20;		// the crc32 instruction with it
constexpr std::uint32_t ECX_X2APIC = 1u << 21;		// the local APIC through MSRs
constexpr std::uint32_t ECX_TSC_DEADLINE = 1u << 24;	// APIC timer "interrupt at TSC value"
constexpr std::uint32_t ECX_XSAVE = 1u << 26;		// xsave, xrstor, XCR0
constexpr std::uint32_t ECX_AVX = 1u << 28;

// Extended leaf 0x80000001, EDX
constexpr std::uint32_t EXT_EDX_NX = 1u << 20;	// no-execute page bit (needs PAE + EFER.NXE)
constexpr std::uint32_t EXT_EDX_LM = 1u << 29;	// long mode (64bit)

// Extended leaf 0x80000007, EDX (advanced power management)
constexpr std::uint32_t POWER_EDX_INVARIANT_TSC = 1u << 8;	// the TSC counts at one rate in every power state

// NX is enabled in EFER bit 11
constexpr std::uint32_t MSR_EFER = 0xC0000080;
constexpr std::uint32_t EFER_NXE = 1u << 11;

// The local APIC's base (qos/kernel/apic.h): physical address (bits 12 and up),
// and three flags
constexpr std::uint32_t MSR_APIC_BASE = 0x1B;
constexpr std::uint32_t APIC_BASE_BSP = 1u << 8;	// this is the boot processor
constexpr std::uint32_t APIC_BASE_X2APIC = 1u << 10;	// x2APIC mode (registers as MSRs)
constexpr std::uint32_t APIC_BASE_ENABLE = 1u << 11;	// the APIC is on (globally)
constexpr std::uint32_t APIC_BASE_ADDRESS = 0xFFFFF000;

// RDMSR / WRMSR (only when has_edx(EDX_MSR); a missing MSR raises #GP)
inline std::uint64_t read_msr(const std::uint32_t msr)
{
	std::uint32_t low, high;
	asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
	return (std::uint64_t{high} << 32) | low;
}

inline void write_msr(const std::uint32_t msr, const std::uint64_t value)
{
	asm volatile("wrmsr" : : "c"(msr), "a"(static_cast<std::uint32_t>(value)),
		"d"(static_cast<std::uint32_t>(value >> 32)));
}

struct Features {
	bool available = false;			// the CPUID instruction exists
	std::uint32_t max_leaf = 0;		// highest basic leaf
	std::uint32_t max_ext_leaf = 0;		// highest extended leaf (0x8000xxxx)
	std::uint32_t edx = 0;			// leaf 1 EDX
	std::uint32_t ecx = 0;			// leaf 1 ECX
	std::uint32_t ext_edx = 0;		// leaf 0x80000001 EDX
	std::uint32_t ext_ecx = 0;		// leaf 0x80000001 ECX
	std::uint32_t power_edx = 0;		// leaf 0x80000007 EDX

	constexpr bool has_edx(const std::uint32_t edx_bit) const { return (edx & edx_bit) != 0; }
	constexpr bool has_ecx(const std::uint32_t ecx_bit) const { return (ecx & ecx_bit) != 0; }
	constexpr bool has_ext_edx(const std::uint32_t ext_edx_bit) const { return (ext_edx & ext_edx_bit) != 0; }
	constexpr bool has_power_edx(const std::uint32_t power_edx_bit) const { return (power_edx & power_edx_bit) != 0; }
};

// Run CPUID and collect the feature words
QOS_CALL Features detect();

} // namespace qos::cpuid
