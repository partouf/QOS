// The performance counters (counters.h)
#include "counters.h"

#include "qos/abi/hardware.h"
#include "qos/cpuid.h"
#include "qos/memory.h"
#include "qos/text_line.h"
#include "qos/modules/cpus.h"
#include "qos/modules/debug.h"
#include "qos/modules/perf.h"

#include <atomic>
#include <cpuid.h>
#include <cstdint>
#include <string_view>
#include <vector>

namespace perf::counters::detail {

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
constexpr std::uint16_t AMD_MIN_FAMILY = 0x10;
constexpr std::uint16_t INTEL_MIN_FAMILY = 6;
QOS_HARDWARE(DRIVEN) = {	// which of these have them, CPUID says (find_counters)
	qos::hardware::processors("performance counters (Intel)", qos::hardware::ProcessorVendor::INTEL, INTEL_MIN_FAMILY, 0xFFFF),
	qos::hardware::processors("performance counters (AMD)", qos::hardware::ProcessorVendor::AMD, AMD_MIN_FAMILY, 0xFFFF),
};
constexpr std::uint32_t AMD_COUNTERS = 4;
constexpr std::uint32_t AMD_COUNTER_BITS = 48;
constexpr std::uint32_t AMD_PERF_EVT_SEL0 = 0xC0010000;
constexpr std::uint32_t AMD_PERF_CTR0 = 0xC0010004;
// No CPUID bit says the four are there; under a hypervisor, which may not
// emulate them (a missing MSR raises #GP in ring 0), only with the core
// extension's bit, which hypervisors set when they give the counters
constexpr std::uint32_t ECX_HYPERVISOR = 1u << 31;	// leaf 1
constexpr std::uint32_t EXT_ECX_PERF_CTR_CORE = 1u << 23;	// leaf 0x80000001
constexpr std::uint64_t EVENT_ENABLE = 1u << 22;
constexpr std::uint32_t IA32_PERFEVTSEL0 = 0x186;
constexpr std::uint32_t IA32_PMC0 = 0xC1;

Info found{};
std::vector<std::uint8_t> is_core_set_up;	// by processor number: 1 once set_up ran there

void mark_set_up()
{
	const auto cpu = cpus::current();
	if (cpu < is_core_set_up.size()) {
		std::atomic_ref<std::uint8_t>{is_core_set_up[cpu]}.store(1, std::memory_order_release);
	}
}

void set_cr4_pce()
{
	std::uintptr_t cr4;	// control registers are 64 bits in 64-bit code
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
	mark_set_up();
}

void set_up_amd(std::uintptr_t)
{
	count_here(0, AMD_CYCLES);
	count_here(1, AMD_INSTRUCTIONS);
	set_cr4_pce();
	mark_set_up();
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
		const bool is_virtual = (ecx & ECX_HYPERVISOR) != 0;
		unsigned int ext_eax = 0, ext_ebx = 0, ext_ecx = 0, ext_edx = 0;
		const bool has_core_extension = __get_cpuid(0x80000001, &ext_eax, &ext_ebx, &ext_ecx, &ext_edx)
			&& (ext_ecx & EXT_ECX_PERF_CTR_CORE) != 0;
		if (family >= AMD_MIN_FAMILY && (!is_virtual || has_core_extension)) {
			return Info{Vendor::AMD, family, AMD_COUNTERS, AMD_COUNTER_BITS, 0, 0, 0};
		}
	}
	return Info{};
}

// Whether a selector keeps what is written to it (not on a hypervisor that
// ignores the MSRs); on this core, with the counter stopped
bool holds_selection(const Info &info)
{
	const auto select = info.vendor == Vendor::INTEL ? IA32_PERFEVTSEL0 : AMD_PERF_EVT_SEL0;
	const auto test = info.vendor == Vendor::INTEL ? INTEL_CYCLES : AMD_CYCLES;
	qos::cpuid::write_msr(select, test);
	const bool holds = qos::cpuid::read_msr(select) == test;
	qos::cpuid::write_msr(select, 0);
	return holds;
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

} // namespace perf::counters::detail

namespace perf::counters {

void start()
{
	namespace detail = perf::counters::detail;
	auto info = detail::find_counters();
	if (info.vendor == Vendor::NONE) {
		debug::print("perf: no counters\n");
		return;
	}
	if ((info.vendor == Vendor::AMD || info.general_count != 0) && !detail::holds_selection(info)) {
		debug::print("perf: the counters don't keep their settings: none used\n");
		return;
	}
	const auto set_up = info.vendor == Vendor::INTEL ? &detail::set_up_intel : &detail::set_up_amd;
	detail::found = info;	// count_here asks whose they are
	detail::is_core_set_up.assign(cpus::count(), 0);
	detail::found.cores = cpus::run_on_all(reinterpret_cast<std::uintptr_t>(set_up), 0);
	info = detail::found;
	detail::log_found(info);
}

const Info &found()
{
	return detail::found;
}

bool is_set_up(const std::uint32_t cpu)
{
	return cpu < detail::is_core_set_up.size()
		&& std::atomic_ref<std::uint8_t>{detail::is_core_set_up[cpu]}.load(std::memory_order_acquire) != 0;
}

void count_here(const std::uint32_t counter, const std::uint64_t selection)
{
	namespace detail = perf::counters::detail;
	const bool is_intel = detail::found.vendor == Vendor::INTEL;
	const auto select = (is_intel ? detail::IA32_PERFEVTSEL0 : detail::AMD_PERF_EVT_SEL0) + counter;
	qos::cpuid::write_msr(select, 0);	// stopped while it is cleared
	qos::cpuid::write_msr((is_intel ? detail::IA32_PMC0 : detail::AMD_PERF_CTR0) + counter, 0);
	qos::cpuid::write_msr(select, selection | detail::EVENT_ENABLE);
	if (is_intel) {
		qos::cpuid::write_msr(detail::IA32_PERF_GLOBAL_CTRL,
			qos::cpuid::read_msr(detail::IA32_PERF_GLOBAL_CTRL) | std::uint64_t{1} << counter);
	}
}

} // namespace perf::counters
