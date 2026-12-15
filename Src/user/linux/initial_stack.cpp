// The stack a Linux program starts with
#include "initial_stack.h"
#include "system_calls.h"

#include "qos/runtime/pages.h"
#include "qos/runtime/system_call.h"

#include <cpuid.h>
#include <cstdint>
#include <unistd.h>
#include <vector>

namespace linux_layer::initial_stack::detail {

// The auxiliary vector's entries (Linux: include/uapi/linux/auxvec.h)
enum Type : std::uint32_t {
	AT_NULL = 0,
	AT_PHDR = 3,
	AT_PHENT = 4,
	AT_PHNUM = 5,
	AT_PAGESZ = 6,
	AT_BASE = 7,
	AT_FLAGS = 8,
	AT_ENTRY = 9,
	AT_UID = 11,
	AT_EUID = 12,
	AT_GID = 13,
	AT_EGID = 14,
	AT_CLKTCK = 17,
	AT_SECURE = 23,
	AT_RANDOM = 25,
	AT_EXECFN = 31,
	AT_SYSINFO = 32,
};

char random_bytes[16];	// AT_RANDOM's (the C library's canary)

constexpr std::uint32_t USER_DATA = 0x2B;	// GS at a program's start

bool has_sse()
{
	std::uint32_t eax, ebx, ecx, edx;
	return __get_cpuid(1, &eax, &ebx, &ecx, &edx) != 0 && (edx & bit_SSE) != 0;
}

std::uint32_t word(const void *pointer) { return reinterpret_cast<std::uintptr_t>(pointer); }

} // namespace linux_layer::initial_stack::detail

namespace linux_layer::initial_stack {

[[noreturn]] void enter(const elf_file::Image &image, const std::string &path, const std::span<const std::string> arguments,
	const std::span<const std::string> environment)
{
	// its INT 0x80s go to the same entry (they fail if this does)
	qos::runtime::system_call(qos::syscall::LINUX_ENTRY, reinterpret_cast<std::uintptr_t>(&linux_system_call_entry));
	static_cast<void>(getentropy(detail::random_bytes, sizeof(detail::random_bytes)));
	static std::vector<std::uint32_t> words;	// not given back: this function doesn't return
	words.clear();
	words.push_back(arguments.size());
	for (const auto &argument : arguments) {
		words.push_back(detail::word(argument.c_str()));
	}
	words.push_back(0);
	for (const auto &variable : environment) {
		words.push_back(detail::word(variable.c_str()));
	}
	words.push_back(0);
	const std::uint32_t auxiliary[] = {
		detail::AT_SYSINFO, reinterpret_cast<std::uintptr_t>(&linux_system_call_entry),
		detail::AT_PHDR, image.program_headers,
		detail::AT_PHENT, 32,
		detail::AT_PHNUM, image.program_header_count,
		detail::AT_PAGESZ, qos::runtime::PAGE_SIZE,
		detail::AT_BASE, 0,
		detail::AT_FLAGS, 0,
		detail::AT_ENTRY, image.entry,
		detail::AT_UID, 0,
		detail::AT_EUID, 0,
		detail::AT_GID, 0,
		detail::AT_EGID, 0,
		detail::AT_CLKTCK, 100,
		detail::AT_SECURE, 0,
		detail::AT_RANDOM, detail::word(detail::random_bytes),
		detail::AT_EXECFN, detail::word(path.c_str()),
		detail::AT_NULL, 0,
	};
	words.insert(words.end(), std::begin(auxiliary), std::end(auxiliary));

	// The first time this is below what main() uses: from then on there
	static std::uintptr_t top = 0;
	if (top == 0) {
		asm volatile("mov %0, esp" : "=r"(top));
	}

	// Copied to a 16-byte aligned place below it; the registers 0, as Linux
	// has them (EDX: no function to call at the exit), GS without a base,
	// the x87 and MXCSR as at a program's start
	qos::runtime::system_call(qos::syscall::SET_THREAD_BASE, 0);
	if (detail::has_sse()) {
		const std::uint32_t default_mxcsr = 0x1F80;
		asm volatile("ldmxcsr %0" : : "m"(default_mxcsr));
	}
	const auto *from = words.data();
	const auto bytes = words.size() * sizeof(words[0]);
	asm volatile("fninit\n\t"
		"mov gs, ebx\n\t"
		"mov esp, edx\n\t"
		"sub esp, ecx\n\t"
		"and esp, -16\n\t"
		"mov edi, esp\n\t"
		"shr ecx, 2\n\t"
		"cld\n\t"
		"rep movsd\n\t"
		"push eax\n\t"
		"xor eax, eax\n\t"
		"xor ebx, ebx\n\t"
		"xor edx, edx\n\t"
		"xor esi, esi\n\t"
		"xor edi, edi\n\t"
		"xor ebp, ebp\n\t"
		"ret"
		: : "a"(image.entry), "c"(bytes), "S"(from), "d"(top), "b"(detail::USER_DATA) : "memory");
	__builtin_unreachable();
}

} // namespace linux_layer::initial_stack
