#pragma once

// Where a processor sits in the machine (QKernel, Src/cpp/kernel/processors/topology.cpp;
// Docs/Threads.md, "What processors share"): which processors are SMT siblings of one core
// (Hyper-Threading), which share an L2 or an L3 cache, which package they
// are on, and on hybrid processors whether a core is a P- or an E-core.
// Each processor reads it from its own CPUID (read() describes the
// processor that calls it), so every core calls it once as it starts.
//
// The x86 way: an APIC ID is split into fields, thread within core, core
// within package, package; CPUID says how many bits each takes, and how
// many bits of the ID the processors sharing a cache have in common.
// Processors whose IDs agree above a shift share that level:
//
//   const auto place = qos::topology::read();
//   place.core_id() == other.core_id()	// SMT siblings
//   place.l2_id() == other.l2_id()	// one L2 (siblings, an E-core cluster, a Bulldozer module)

#include "qos/qos.h"

#include <cstdint>

namespace qos::topology {

constexpr std::uint8_t UNKNOWN_SHIFT = 0xFF;	// a cache whose sharing isn't known
constexpr std::uint8_t NO_CACHE = 0xFE;		// the processor has no such cache
constexpr std::uint32_t NONE = 0xFFFFFFFF;	// an ID of either

// Which CPUID leaves the APIC ID's split came from
enum class Source : std::uint8_t {
	NONE,		// no CPUID leaf 1: one processor, nothing known
	LEAF_1F,	// Intel's V2 extended topology (also module, tile, die levels)
	LEAF_0B,	// extended topology (Intel since Nehalem, AMD since Zen 2)
	INTEL_LEGACY,	// leaf 1's logical count and leaf 4's cores per package
	AMD_LEGACY,	// leaf 0x80000008's cores per package (and 0x8000001E's threads)
};

// The kind of core (hybrid processors: CPUID leaf 0x1A)
enum class CoreType : std::uint8_t {
	ONE_KIND,	// not a hybrid processor: every core alike
	PERFORMANCE,	// a P-core (Intel "Core")
	EFFICIENCY,	// an E-core (Intel "Atom")
	OTHER,		// hybrid, but a type QOS doesn't know
};

struct Place {
	std::uint32_t apic_id;		// from CPUID (x2APIC ID with leaf 0x1F/0x0B, else the 8-bit initial ID)
	std::uint8_t thread_shift;	// APIC ID bits of the thread within its core
	std::uint8_t package_shift;	// APIC ID bits below the package's
	std::uint8_t l2_shift;		// bits that differ among processors sharing its L2 (or UNKNOWN_SHIFT, NO_CACHE)
	std::uint8_t l3_shift;		// the same for the L3
	CoreType core_type;
	Source source;

	// The same core_id: SMT siblings
	constexpr std::uint32_t core_id() const { return apic_id >> thread_shift; }
	// Its number within its core: 0, 1, ...
	constexpr std::uint32_t thread() const { return apic_id & ((1u << thread_shift) - 1); }
	constexpr std::uint32_t package_id() const { return apic_id >> package_shift; }
	// The same l2_id: one L2 cache; NONE if it has none or it isn't known
	constexpr std::uint32_t l2_id() const { return cache_id(l2_shift); }
	constexpr std::uint32_t l3_id() const { return cache_id(l3_shift); }

private:
	constexpr std::uint32_t cache_id(const std::uint8_t shift) const
	{
		return shift >= 32 ? NONE : apic_id >> shift;
	}
};

// The place of the processor that calls it, from its own CPUID
QOS_CALL Place read();

} // namespace qos::topology
