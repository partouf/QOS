#pragma once

// CPUID feature detection
//
//   const auto cpu = qos::cpuid::detect();
//   if (cpu.has(qos::cpuid::EDX_PAE)) ...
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

// Extended leaf 0x80000001, EDX
constexpr std::uint32_t EXT_EDX_NX = 1u << 20;	// no-execute page bit (needs PAE + EFER.NXE)
constexpr std::uint32_t EXT_EDX_LM = 1u << 29;	// long mode (64bit)

// NX is enabled in EFER bit 11
constexpr std::uint32_t MSR_EFER = 0xC0000080;
constexpr std::uint32_t EFER_NXE = 1u << 11;

struct Features {
	bool available = false;			// the CPUID instruction exists
	std::uint32_t max_leaf = 0;		// highest basic leaf
	std::uint32_t max_ext_leaf = 0;		// highest extended leaf (0x8000xxxx)
	std::uint32_t edx = 0;			// leaf 1 EDX
	std::uint32_t ecx = 0;			// leaf 1 ECX
	std::uint32_t ext_edx = 0;		// leaf 0x80000001 EDX
	std::uint32_t ext_ecx = 0;		// leaf 0x80000001 ECX

	constexpr bool has(const std::uint32_t edx_bit) const { return (edx & edx_bit) != 0; }
	constexpr bool has_ext(const std::uint32_t ext_edx_bit) const { return (ext_edx & ext_edx_bit) != 0; }
};

// Run CPUID and collect the feature words
QOS_CALL Features detect();

} // namespace qos::cpuid
