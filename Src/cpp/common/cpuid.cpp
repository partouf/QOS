// CPUID feature detection (see qos/cpuid.h)
#include "qos/cpuid.h"

#include <cpuid.h>

namespace qos::cpuid {

QOS_CALL Features detect()
{
	Features features;

	// 0 when there is no CPUID instruction (EFLAGS.ID can't be toggled)
	const auto max_leaf = __get_cpuid_max(0, nullptr);
	if (max_leaf == 0) {
		return features;
	}
	features.available = true;
	features.max_leaf = max_leaf;

	unsigned int eax, ebx, ecx, edx;
	if (max_leaf >= 1) {
		__cpuid(1, eax, ebx, ecx, edx);
		features.edx = edx;
		features.ecx = ecx;
	}

	const auto max_ext_leaf = __get_cpuid_max(0x80000000, nullptr);
	if (max_ext_leaf >= 0x80000001) {
		features.max_ext_leaf = max_ext_leaf;
		__cpuid(0x80000001, eax, ebx, ecx, edx);
		features.ext_edx = edx;
		features.ext_ecx = ecx;
	}
	if (max_ext_leaf >= 0x80000007) {
		__cpuid(0x80000007, eax, ebx, ecx, edx);
		features.power_edx = edx;
	}

	return features;
}

} // namespace qos::cpuid
