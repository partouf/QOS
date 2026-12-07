#pragma once
// The temperature AMD processors of families 10h to 16h report (the
// module thermal; as Linux's k10temp, after AMD's BKDGs): plain C++, so
// tools/tests builds it for the host.
//
// Each processor node has a north bridge at PCI bus 0, device 0x18 +
// node; its function 3, register 0xA4 ("Reported Temperature Control")
// holds CurTmp in bits 31-21: Tctl in steps of 1/8 degree C. Family 15h
// models 60h-7Fh keep it elsewhere (k10temp reads it through the root
// complex): not supported here.

#include <cstdint>

namespace qos::thermal::amd {

constexpr std::uint16_t PCI_VENDOR = 0x1022;
constexpr std::uint32_t FIRST_NODE_SLOT = 0x18;	// node n at slot 0x18 + n, bus 0
constexpr std::uint32_t MAX_NODES = 8;
constexpr std::uint32_t MISC_FUNCTION = 3;
constexpr std::uint32_t REPORTED_TEMPERATURE = 0xA4;	// D18F3xA4

// From CPUID leaf 1 EAX: the family (the extended family added from 0Fh
// on) and the model (the extended model too)
std::uint32_t family_of(std::uint32_t cpuid_eax);
std::uint32_t model_of(std::uint32_t cpuid_eax);

// Whether this family and model report their temperature in D18F3xA4
bool is_supported(std::uint32_t family, std::uint32_t model);

// D18F3xA4's value as thousandths of a degree C: CurTmp (bits 31-21) * 125
std::int32_t millicelsius_from(std::uint32_t reported);

} // namespace qos::thermal::amd
