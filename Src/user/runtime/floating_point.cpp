// Keeping the floating point registers (qos/runtime/floating_point.h)
#include "qos/runtime/floating_point.h"

#include <cpuid.h>
#include <cstdint>

namespace qos::runtime::floating_point::detail {

enum class Way : std::uint8_t { NOT_KNOWN, FNSAVE, FXSAVE, XSAVE };

constexpr std::uint32_t FXSAVE_SIZE = 512;	// fnsave's 108 fit in it
constexpr std::uint32_t HEADER_SIZE = 64;	// xsave's, behind the same 512
constexpr std::uint32_t XSAVE_LEAF = 13;	// CPUID's: EBX the size of what is on
constexpr std::uintptr_t ALIGNMENT = 64;
constexpr std::uint32_t ALL = 0xFFFFFFFF;	// of what is on

// Found out once: CPUID is slow in a virtual machine
Way known_way;
std::uint32_t known_size;

Way way()
{
	if (__atomic_load_n(&known_way, __ATOMIC_ACQUIRE) == Way::NOT_KNOWN) {
		std::uint32_t eax, ebx, ecx, edx;
		const bool has_features = __get_cpuid(1, &eax, &ebx, &ecx, &edx) != 0;
		auto found = has_features && (edx & bit_FXSAVE) != 0 ? Way::FXSAVE : Way::FNSAVE;
		auto size = FXSAVE_SIZE;
		if (has_features && (ecx & bit_OSXSAVE) != 0 && __get_cpuid_count(XSAVE_LEAF, 0, &eax, &ebx, &ecx, &edx) != 0) {
			found = Way::XSAVE;
			size = ebx;
		}
		__atomic_store_n(&known_size, size, __ATOMIC_RELAXED);
		__atomic_store_n(&known_way, found, __ATOMIC_RELEASE);
	}
	return known_way;
}

std::uintptr_t aligned(const void *const room)
{
	return (reinterpret_cast<std::uintptr_t>(room) + ALIGNMENT - 1) & ~(ALIGNMENT - 1);
}

// Restoring refuses anything in its reserved bytes. Not with memset, nor in
// a form the compiler makes one of: that may use the registers to be saved
void clear_header(const std::uintptr_t header)
{
	for (std::uint32_t i = 0; i < HEADER_SIZE; i += sizeof(std::uint64_t)) {
		__atomic_store_n(reinterpret_cast<std::uint64_t *>(header + i), std::uint64_t{0}, __ATOMIC_RELAXED);
	}
}

} // namespace qos::runtime::floating_point::detail

namespace qos::runtime::floating_point {

std::size_t room()
{
	detail::way();
	return detail::known_size + detail::ALIGNMENT - 1;
}

void save(void *const into)
{
	const auto at = detail::aligned(into);
	switch (detail::way()) {
	case detail::Way::XSAVE:
		detail::clear_header(at + detail::FXSAVE_SIZE);
#if defined(__x86_64__)
		asm volatile("xsave64 [%0]" : : "r"(at), "a"(detail::ALL), "d"(detail::ALL) : "memory");
#else
		asm volatile("xsave [%0]" : : "r"(at), "a"(detail::ALL), "d"(detail::ALL) : "memory");
#endif
		break;
	case detail::Way::FXSAVE:
#if defined(__x86_64__)
		asm volatile("fxsave64 [%0]" : : "r"(at) : "memory");
#else
		asm volatile("fxsave [%0]" : : "r"(at) : "memory");
#endif
		break;
	default:
		asm volatile("fnsave [%0]\n\tfrstor [%0]" : : "r"(at) : "memory");	// fnsave clears them
	}
}

void restore(const void *const from)
{
	const auto at = detail::aligned(from);
	switch (detail::way()) {
	case detail::Way::XSAVE:
#if defined(__x86_64__)
		asm volatile("xrstor64 [%0]" : : "r"(at), "a"(detail::ALL), "d"(detail::ALL) : "memory");
#else
		asm volatile("xrstor [%0]" : : "r"(at), "a"(detail::ALL), "d"(detail::ALL) : "memory");
#endif
		break;
	case detail::Way::FXSAVE:
#if defined(__x86_64__)
		asm volatile("fxrstor64 [%0]" : : "r"(at) : "memory");
#else
		asm volatile("fxrstor [%0]" : : "r"(at) : "memory");
#endif
		break;
	default:
		asm volatile("frstor [%0]" : : "r"(at) : "memory");
	}
}

} // namespace qos::runtime::floating_point
