// dladdr (<dlfcn.h>): which loaded file an address belongs to. Knows the
// program's own code, from the bounds Src/user/user.ld puts around it; the
// program was loaded at the start of its code (0x400000, not moved). No
// symbol names: those are in the file only (libbacktrace and cpptrace
// read them there).
#include "qos/runtime/program.h"

#include <dlfcn.h>

#include <cstdint>

extern "C" const char __code_start[], __code_end[];

extern "C" int dladdr(const void *const address, Dl_info *const info)
{
	const auto *const place = static_cast<const char *>(address);
	const auto at = reinterpret_cast<std::uintptr_t>(place);
	if (info == nullptr || at < reinterpret_cast<std::uintptr_t>(__code_start)
		|| at >= reinterpret_cast<std::uintptr_t>(__code_end)) {
		return 0;
	}
	// The name ends with a '\0' (qos/runtime/program.h)
	info->dli_fname = qos::runtime::program_name().data();
	info->dli_fbase = const_cast<char *>(__code_start);
	info->dli_sname = nullptr;
	info->dli_saddr = nullptr;
	return 1;
}
