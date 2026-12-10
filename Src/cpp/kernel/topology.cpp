// Where a processor sits in the machine (see qos/kernel/topology.h)
#include "qos/kernel/topology.h"

#include <cpuid.h>
#include <cstdint>

namespace qos::topology::detail {

struct Registers {
	std::uint32_t eax, ebx, ecx, edx;
};

Registers cpuid(const std::uint32_t leaf, const std::uint32_t subleaf = 0)
{
	unsigned int eax, ebx, ecx, edx;
	__cpuid_count(leaf, subleaf, eax, ebx, ecx, edx);
	return {eax, ebx, ecx, edx};
}

constexpr std::uint32_t bits(const std::uint32_t value, const std::uint32_t low, const std::uint32_t count)
{
	return (value >> low) & ((1u << count) - 1);
}

// The ID bits count values need (1 -> 0, 2 -> 1, 3 and 4 -> 2, ...)
constexpr std::uint8_t bits_for(const std::uint32_t count)
{
	std::uint8_t shift = 0;
	while (shift < 31 && (1u << shift) < count) {
		++shift;
	}
	return shift;
}

constexpr std::uint32_t LEAF1_EDX_HTT = 1u << 28;		// leaf 1 EBX[23:16] is valid
constexpr std::uint32_t LEAF7_EDX_HYBRID = 1u << 15;
constexpr std::uint32_t EXT_ECX_TOPOLOGY_EXTENSIONS = 1u << 22;	// AMD: leaves 0x8000001D/1E

// Leaves 0x0B and 0x1F, ECX[15:8]
constexpr std::uint32_t LEVEL_INVALID = 0;
constexpr std::uint32_t LEVEL_SMT = 1;
constexpr std::uint32_t MAX_LEVELS = 8;

// Leaf 0x1A, EAX[31:24]
constexpr std::uint32_t CORE_TYPE_ATOM = 0x20;
constexpr std::uint32_t CORE_TYPE_CORE = 0x40;

// Leaves 4 and 0x8000001D, EAX
constexpr std::uint32_t CACHE_NONE = 0;
constexpr std::uint32_t CACHE_INSTRUCTIONS = 2;
constexpr std::uint32_t MAX_CACHES = 16;

constexpr std::uint32_t AMD_FAMILY_ZEN = 0x17;

struct Limits {
	std::uint32_t max_leaf;
	std::uint32_t max_ext_leaf;
	bool is_amd;		// AMD or Hygon: the 0x8000xxxx topology leaves
	std::uint32_t family;	// with the extended family added
};

Limits limits()
{
	const auto vendor = cpuid(0);
	// "AuthenticAMD" and "HygonGenuine": EBX holds the first four letters
	constexpr std::uint32_t AUTH = 0x68747541;
	constexpr std::uint32_t HYGO = 0x6F677948;
	const auto signature = cpuid(1).eax;
	auto family = bits(signature, 8, 4);
	if (family == 0xF) {
		family += bits(signature, 20, 8);
	}
	return {vendor.eax, cpuid(0x80000000).eax, vendor.ebx == AUTH || vendor.ebx == HYGO, family};
}

// From leaf 0x1F or 0x0B, if it describes levels: the SMT level's shift and
// the last level's (the package's); false if the leaf has none
bool read_extended(const std::uint32_t leaf, Place &place)
{
	place.thread_shift = 0;
	bool has_level = false;
	for (std::uint32_t subleaf = 0; subleaf < MAX_LEVELS; ++subleaf) {
		const auto level = cpuid(leaf, subleaf);
		const auto type = bits(level.ecx, 8, 8);
		if (type == LEVEL_INVALID) {
			break;
		}
		const auto shift = static_cast<std::uint8_t>(bits(level.eax, 0, 5));
		if (type == LEVEL_SMT) {
			place.thread_shift = shift;
		}
		place.package_shift = shift;
		place.apic_id = level.edx;
		has_level = true;
	}
	return has_level;
}

void read_intel_legacy(const Limits &limits, Place &place)
{
	const auto leaf1 = cpuid(1);
	const std::uint32_t logical = (leaf1.edx & LEAF1_EDX_HTT) != 0 ? bits(leaf1.ebx, 16, 8) : 1;
	const std::uint32_t cores = limits.max_leaf >= 4 ? bits(cpuid(4).eax, 26, 6) + 1 : 1;
	place.package_shift = bits_for(logical);
	place.thread_shift = bits_for(logical > cores ? logical / cores : 1);
	place.source = Source::INTEL_LEGACY;
}

void read_amd_legacy(const Limits &limits, Place &place)
{
	if (limits.max_ext_leaf >= 0x80000008) {
		const auto ecx = cpuid(0x80000008).ecx;
		const auto id_bits = bits(ecx, 12, 4);
		place.package_shift = id_bits != 0 ? static_cast<std::uint8_t>(id_bits) : bits_for(bits(ecx, 0, 8) + 1);
	}
	// 0x8000001E's count is threads per core from Zen on, but cores per
	// compute unit on Bulldozer: those share an L2 (leaf 0x8000001D says so)
	const bool has_extensions = (cpuid(0x80000001).ecx & EXT_ECX_TOPOLOGY_EXTENSIONS) != 0;
	if (limits.family >= AMD_FAMILY_ZEN && has_extensions && limits.max_ext_leaf >= 0x8000001E) {
		place.thread_shift = bits_for(bits(cpuid(0x8000001E).ebx, 8, 8) + 1);
	}
	place.source = Source::AMD_LEGACY;
}

// The L2 and L3 shifts from a deterministic cache leaf (4 or 0x8000001D):
// EAX[4:0] type, [7:5] level, [25:14] processors sharing it - 1
bool read_caches(const std::uint32_t leaf, Place &place)
{
	std::uint8_t l2_shift = NO_CACHE;	// a level the leaf doesn't list isn't there
	std::uint8_t l3_shift = NO_CACHE;
	bool has_cache = false;
	for (std::uint32_t subleaf = 0; subleaf < MAX_CACHES; ++subleaf) {
		const auto eax = cpuid(leaf, subleaf).eax;
		const auto type = bits(eax, 0, 5);
		if (type == CACHE_NONE) {
			break;
		}
		has_cache = true;
		if (type == CACHE_INSTRUCTIONS) {
			continue;
		}
		const auto shift = bits_for(bits(eax, 14, 12) + 1);
		switch (bits(eax, 5, 3)) {
		case 2:
			l2_shift = shift;
			break;
		case 3:
			l3_shift = shift;
			break;
		default:
			break;
		}
	}
	if (has_cache) {
		place.l2_shift = l2_shift;
		place.l3_shift = l3_shift;
	}
	return has_cache;
}

// AMD before the cache topology leaf (K8 to Bobcat): leaf 0x80000006 gives
// sizes only; the L2 is a core's own, an L3 the package's
void read_amd_cache_sizes(const Limits &limits, Place &place)
{
	if (limits.max_ext_leaf < 0x80000006) {
		return;
	}
	const auto sizes = cpuid(0x80000006);
	place.l2_shift = bits(sizes.ecx, 16, 16) != 0 ? place.thread_shift : NO_CACHE;
	place.l3_shift = bits(sizes.edx, 18, 14) != 0 ? place.package_shift : NO_CACHE;
}

CoreType core_type(const Limits &limits)
{
	if (limits.max_leaf < 7 || (cpuid(7).edx & LEAF7_EDX_HYBRID) == 0) {
		return CoreType::ONE_KIND;
	}
	if (limits.max_leaf < 0x1A) {
		return CoreType::OTHER;
	}
	switch (bits(cpuid(0x1A).eax, 24, 8)) {
	case CORE_TYPE_CORE:
		return CoreType::PERFORMANCE;
	case CORE_TYPE_ATOM:
		return CoreType::EFFICIENCY;
	default:
		return CoreType::OTHER;
	}
}

} // namespace qos::topology::detail

namespace qos::topology {

QOS_CALL Place read()
{
	Place place{0, 0, 0, UNKNOWN_SHIFT, UNKNOWN_SHIFT, CoreType::ONE_KIND, Source::NONE};
	if (__get_cpuid_max(0, nullptr) < 1) {
		return place;
	}
	const auto limits = detail::limits();
	place.apic_id = detail::bits(detail::cpuid(1).ebx, 24, 8);
	if (limits.max_leaf >= 0x1F && detail::read_extended(0x1F, place)) {
		place.source = Source::LEAF_1F;
	} else if (limits.max_leaf >= 0x0B && detail::read_extended(0x0B, place)) {
		place.source = Source::LEAF_0B;
	} else if (limits.is_amd) {
		detail::read_amd_legacy(limits, place);
	} else {
		detail::read_intel_legacy(limits, place);
	}

	if (limits.is_amd) {
		const bool has_extensions = (detail::cpuid(0x80000001).ecx & detail::EXT_ECX_TOPOLOGY_EXTENSIONS) != 0;
		if (!has_extensions || limits.max_ext_leaf < 0x8000001D || !detail::read_caches(0x8000001D, place)) {
			detail::read_amd_cache_sizes(limits, place);
		}
	} else if (limits.max_leaf >= 4) {
		detail::read_caches(4, place);
	}
	place.core_type = detail::core_type(limits);
	return place;
}

} // namespace qos::topology
