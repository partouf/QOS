// The stack a Linux program starts with
#include "initial_stack.h"
#include "memory.h"
#include "system_calls.h"
#include "threads.h"

#include "qos/runtime/pages.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"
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

std::uintptr_t word(const void *pointer) { return reinterpret_cast<std::uintptr_t>(pointer); }

} // namespace linux_layer::initial_stack::detail

namespace linux_layer::initial_stack {

[[noreturn]] void enter(const elf_file::Image &image, const std::string &path, const std::span<const std::string> arguments,
	const std::span<const std::string> environment)
{
	if (!threads::prepare_first()) {
		qos::runtime::println(qos::runtime::stream::err(), "linux: no memory for a stack for the program's system calls");
		qos::runtime::exit(1);
	}
	// its INT 0x80s go to the same entry (they fail if this does)
	qos::runtime::system_call(qos::syscall::LINUX_ENTRY, reinterpret_cast<std::uintptr_t>(&linux_system_call_entry));
	static_cast<void>(getentropy(detail::random_bytes, sizeof(detail::random_bytes)));
	// The strings one after another in one block, as Linux has them at the
	// stack's top: the arguments, then the environment, then the path.
	// Programs count on it: libuv's process title (Node's process.title,
	// which npm sets) takes the room from argv[0] to the last argument's
	// end, and clears it: with each string a block of its own, that ran
	// across this program's heap.
	static std::vector<char> strings;	// not given back: this function doesn't return
	strings.clear();
	std::vector<std::size_t> starts;
	const auto add = [&starts](const std::string &text) {
		starts.push_back(strings.size());
		strings.insert(strings.end(), text.begin(), text.end());
		strings.push_back('\0');
	};
	for (const auto &argument : arguments) {
		add(argument);
	}
	for (const auto &variable : environment) {
		add(variable);
	}
	add(path);
	const auto string_at = [&starts](const std::size_t index) { return detail::word(strings.data() + starts[index]); };
	static std::vector<std::uintptr_t> words;
	words.clear();
	words.push_back(arguments.size());
	for (std::size_t i = 0; i < arguments.size(); ++i) {
		words.push_back(string_at(i));
	}
	words.push_back(0);
	for (std::size_t i = 0; i < environment.size(); ++i) {
		words.push_back(string_at(arguments.size() + i));
	}
	words.push_back(0);
	// a 64-bit program makes its calls with SYSCALL: no AT_SYSINFO
	const std::uintptr_t auxiliary[] = {
#if !defined(__x86_64__)
		detail::AT_SYSINFO, reinterpret_cast<std::uintptr_t>(&linux_system_call_entry),
#endif
		detail::AT_PHDR, image.program_headers,
		detail::AT_PHENT, sizeof(elf_file::ProgramHeader),
		detail::AT_PHNUM, image.program_header_count,
		detail::AT_PAGESZ, qos::runtime::PAGE_SIZE,
		detail::AT_BASE, image.interpreter_base,
		detail::AT_FLAGS, 0,
		detail::AT_ENTRY, image.program_entry,
		detail::AT_UID, getuid(),
		detail::AT_EUID, getuid(),
		detail::AT_GID, getgid(),
		detail::AT_EGID, getgid(),
		detail::AT_CLKTCK, 100,
		detail::AT_SECURE, 0,
		detail::AT_RANDOM, detail::word(detail::random_bytes),
		detail::AT_EXECFN, string_at(arguments.size() + environment.size()),
		detail::AT_NULL, 0,
	};
	words.insert(words.end(), std::begin(auxiliary), std::end(auxiliary));

	// The first time this is below what main() uses: from then on there
	static std::uintptr_t top = 0;
	if (top == 0) {
#if defined(__x86_64__)
		asm volatile("mov %0, rsp" : "=r"(top));
#else
		asm volatile("mov %0, esp" : "=r"(top));
#endif
	}

	// Copied to a 16-byte aligned place below it; the registers 0, as Linux
	// has them (EDX: no function to call at the exit), GS without a base,
	// the x87 and MXCSR as at a program's start
	memory::forget_thread_area();
	if (detail::has_sse()) {
		const std::uint32_t default_mxcsr = 0x1F80;
		asm volatile("ldmxcsr %0" : : "m"(default_mxcsr));
	}
	const auto *from = words.data();
	const auto bytes = words.size() * sizeof(words[0]);
#if defined(__x86_64__)
	// RDX 0 too; no GS to set (FS's base is 0: forget_thread_area)
	register const std::uintptr_t entry asm("r11") = image.entry;
	asm volatile("fninit\n\t"
		"mov rsp, rdx\n\t"
		"sub rsp, rcx\n\t"
		"and rsp, -16\n\t"
		"mov rdi, rsp\n\t"
		"shr rcx, 3\n\t"
		"cld\n\t"
		"rep movsq\n\t"
		"xor eax, eax\n\t"
		"xor ebx, ebx\n\t"
		"xor ecx, ecx\n\t"
		"xor edx, edx\n\t"
		"xor esi, esi\n\t"
		"xor edi, edi\n\t"
		"xor ebp, ebp\n\t"
		"xor r8d, r8d\n\t"
		"xor r9d, r9d\n\t"
		"xor r10d, r10d\n\t"
		"xor r12d, r12d\n\t"
		"xor r13d, r13d\n\t"
		"xor r14d, r14d\n\t"
		"xor r15d, r15d\n\t"
		"jmp r11"
		: : "r"(entry), "c"(bytes), "S"(from), "d"(top) : "memory");
#else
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
#endif
	__builtin_unreachable();
}

} // namespace linux_layer::initial_stack
