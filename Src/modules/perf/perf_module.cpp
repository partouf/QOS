// The module perf: the performance counters switched on on every core
// (interface qos/modules/perf.h, Docs/Perf.md). init finds them with CPUID
// and has QKernel's module cpus run the setup on every core: each core has
// its own counters and its own CR4.
#include "qos/modules/perf.h"
#include "qos/modules/cpus.h"
#include "qos/modules/debug.h"
#include "qos/abi/module_api.h"
#include "qos/cpuid.h"
#include "qos/memory.h"
#include "qos/text_line.h"

#include <cpuid.h>
#include <cstdint>
#include <span>
#include <string_view>

namespace perf::detail {

constexpr std::uint32_t CR4_PCE = 1u << 8;	// rdpmc allowed in ring 3

// Intel's architectural performance monitoring (CPUID leaf 0xA)
constexpr std::uint32_t INTEL_LEAF = 0xA;
constexpr std::uint32_t INTEL_MIN_VERSION = 2;	// IA32_PERF_GLOBAL_CTRL
constexpr std::uint32_t INTEL_FIXED_NEEDED = 3;
constexpr std::uint32_t IA32_FIXED_CTR0 = 0x309;	// instructions, then core cycles, reference cycles
constexpr std::uint32_t IA32_FIXED_CTR_CTRL = 0x38D;
constexpr std::uint32_t IA32_PERF_GLOBAL_CTRL = 0x38F;
constexpr std::uint64_t FIXED_ALL_RINGS = 0x333;	// 4 bits per fixed counter: ring 0 and 3, no interrupt
constexpr std::uint64_t GLOBAL_FIXED_BITS = 7ull << 32;

// AMD's counters (family 10h and later: PerfEvtSel0..3, PerfCtr0..3)
constexpr std::uint32_t AMD_MIN_FAMILY = 0x10;
constexpr std::uint32_t AMD_COUNTERS = 4;
constexpr std::uint32_t AMD_COUNTER_BITS = 48;
constexpr std::uint32_t AMD_PERF_EVT_SEL0 = 0xC0010000;
constexpr std::uint32_t AMD_PERF_CTR0 = 0xC0010004;
constexpr std::uint64_t EVENT_USR = 1u << 16;
constexpr std::uint64_t EVENT_OS = 1u << 17;
constexpr std::uint64_t EVENT_ENABLE = 1u << 22;
constexpr std::uint64_t AMD_CYCLES_NOT_HALTED = 0x76;
constexpr std::uint64_t AMD_INSTRUCTIONS_RETIRED = 0xC0;

Info found{};

void set_cr4_pce()
{
	std::uint32_t cr4;
	asm volatile("mov %0, cr4" : "=r"(cr4));
	asm volatile("mov cr4, %0" : : "r"(cr4 | CR4_PCE));
}

// Run on every core (cpus::run_on_all), interrupts off
void set_up_intel(std::uintptr_t)
{
	for (std::uint32_t i = 0; i < INTEL_FIXED_NEEDED; ++i) {
		qos::cpuid::write_msr(IA32_FIXED_CTR0 + i, 0);
	}
	qos::cpuid::write_msr(IA32_FIXED_CTR_CTRL, FIXED_ALL_RINGS);
	qos::cpuid::write_msr(IA32_PERF_GLOBAL_CTRL, qos::cpuid::read_msr(IA32_PERF_GLOBAL_CTRL) | GLOBAL_FIXED_BITS);
	set_cr4_pce();
}

void set_up_amd(std::uintptr_t)
{
	const std::uint64_t events[] = {AMD_CYCLES_NOT_HALTED, AMD_INSTRUCTIONS_RETIRED};
	for (std::uint32_t i = 0; i < sizeof(events) / sizeof(events[0]); ++i) {
		qos::cpuid::write_msr(AMD_PERF_EVT_SEL0 + i, 0);	// stopped while it is cleared
		qos::cpuid::write_msr(AMD_PERF_CTR0 + i, 0);
		qos::cpuid::write_msr(AMD_PERF_EVT_SEL0 + i, events[i] | EVENT_USR | EVENT_OS | EVENT_ENABLE);
	}
	set_cr4_pce();
}

bool is_vendor(const char (&name)[13])
{
	unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
	__cpuid(0, eax, ebx, ecx, edx);
	const std::uint32_t words[] = {ebx, edx, ecx};
	return memcmp(words, name, 12) == 0;
}

// What this processor has, or vendor NONE
Info find_counters()
{
	unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
	if (is_vendor("GenuineIntel") && __get_cpuid_max(0, nullptr) >= INTEL_LEAF) {
		__cpuid(INTEL_LEAF, eax, ebx, ecx, edx);
		const Info info{Vendor::INTEL, eax & 0xFF, (eax >> 8) & 0xFF, (eax >> 16) & 0xFF, edx & 0x1F, (edx >> 5) & 0xFF, 0};
		if (info.version >= INTEL_MIN_VERSION && info.fixed_count >= INTEL_FIXED_NEEDED) {
			return info;
		}
	} else if (is_vendor("AuthenticAMD")) {
		__cpuid(1, eax, ebx, ecx, edx);
		const auto family = ((eax >> 8) & 0xF) + ((eax >> 20) & 0xFF);
		if (family >= AMD_MIN_FAMILY) {
			return Info{Vendor::AMD, family, AMD_COUNTERS, AMD_COUNTER_BITS, 0, 0, 0};
		}
	}
	return Info{};
}

void log_found(const Info &info)
{
	qos::TextLine line;
	line.add("perf: ");
	if (info.vendor == Vendor::INTEL) {
		line.add("Intel v");
		line.add_number(info.version);
	} else {
		constexpr std::string_view HEX_DIGITS = "0123456789abcdef";
		const char family[] = {HEX_DIGITS[(info.version >> 4) & 0xF], HEX_DIGITS[info.version & 0xF], 'h'};
		line.add("AMD family ");
		line.add(std::string_view{family, sizeof(family)});
	}
	line.add(", ");
	line.add_number(info.general_count);
	line.add(" counters x ");
	line.add_number(info.general_bits);
	line.add(" bits");
	if (info.fixed_count != 0) {
		line.add(", ");
		line.add_number(info.fixed_count);
		line.add(" fixed x ");
		line.add_number(info.fixed_bits);
		line.add(" bits");
	} else {
		line.add(" (0: cycles, 1: instructions)");
	}
	line.add(", on ");
	line.add_number(info.cores);
	line.add(" of ");
	line.add_number(cpus::count());
	line.add(" cores\n");
	debug::print(line.view());
}

std::uint32_t init(const qos::module_api::Environment &)
{
	auto info = find_counters();
	if (info.vendor == Vendor::NONE) {
		debug::print("perf: no counters\n");
		return 0;	// loaded anyway: info() says NONE
	}
	const auto set_up = info.vendor == Vendor::INTEL ? &set_up_intel : &set_up_amd;
	info.cores = cpus::run_on_all(reinterpret_cast<std::uintptr_t>(set_up), 0);
	found = info;
	log_found(found);
	return 0;
}

} // namespace perf::detail

bool perf::info(const std::span<char> out)
{
	if (out.size() != sizeof(Info)) {
		return false;
	}
	memcpy(out.data(), &detail::found, sizeof(Info));
	return true;
}

namespace perf::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::span<char>)>(perf::info)>("info"),
};

} // namespace perf::detail

QOS_MODULE("perf", perf::detail::EXPORTS, perf::detail::init);
