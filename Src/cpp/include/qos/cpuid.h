#pragma once

// CPUID feature detection
//
// Implemented in NASM (Src/include/cpuid.inc) for now. Call cpuid_detect
// (CPUID_DETECT) once, then test features with e.g.
//   if (CPUID_FEAT_EDX & qos::cpuid::EDX_PAE) ...
// The words stay 0 when CPUID or a leaf is not available.

#include <cstdint>

// Fill the CPUID_* words below. Preserves every register.
extern "C" void CPUID_DETECT();

extern "C" std::uint8_t CPUID_AVAILABLE;	// 1 when the CPUID instruction exists
extern "C" std::uint32_t CPUID_MAX_LEAF;	// highest basic leaf
extern "C" std::uint32_t CPUID_MAX_EXT_LEAF;	// highest extended leaf (0x8000xxxx)
extern "C" std::uint32_t CPUID_FEAT_EDX;	// leaf 1 EDX
extern "C" std::uint32_t CPUID_FEAT_ECX;	// leaf 1 ECX
extern "C" std::uint32_t CPUID_EXT_FEAT_EDX;	// leaf 0x80000001 EDX
extern "C" std::uint32_t CPUID_EXT_FEAT_ECX;	// leaf 0x80000001 ECX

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

} // namespace qos::cpuid
