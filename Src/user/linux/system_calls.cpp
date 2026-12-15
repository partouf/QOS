// The Linux system calls of the program this one runs (system_calls.h):
// each done with what QOS has (libposix, the modules). One that isn't there
// is ENOSYS, and reported once.
#include "system_calls.h"

#include "qos/runtime/pages.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"

#include <bitset>
#include <cerrno>
#include <sys/mman.h>
#include <sys/uio.h>
#include <unistd.h>

// No x87 or SSE instruction may run in here: a system call keeps the
// program's floating point registers (this program is built for an i686)
asm(R"(
	.globl linux_system_call_entry
	.type linux_system_call_entry, @function
linux_system_call_entry:
	pushfd
	push ebp
	push edi
	push esi
	push edx
	push ecx
	push ebx
	push eax
	mov ebp, esp
	and esp, -16
	sub esp, 12
	push ebp
	cld
	call linux_system_call
	mov esp, ebp
	mov [esp], eax
	pop eax
	pop ebx
	pop ecx
	pop edx
	pop esi
	pop edi
	pop ebp
	popfd
	ret
)");

namespace linux_layer::system_calls::detail {

// Linux's numbers (i386)
enum Number : std::uint32_t {
	EXIT = 1,
	WRITE = 4,
	GETPID = 20,
	BRK = 45,
	MUNMAP = 91,
	MPROTECT = 125,
	WRITEV = 146,
	MMAP2 = 192,
	SET_THREAD_AREA = 243,
	EXIT_GROUP = 252,
	NUMBERS = 512,	// none from here on
};

// Linux's error numbers, where they aren't those of QOS's C library
constexpr std::int32_t LINUX_ENOSYS = 38;

// What a POSIX function returned, as Linux returns it: -errno for an error
std::int32_t result_of(const std::int32_t returned)
{
	return returned >= 0 ? returned : errno == ENOSYS ? -LINUX_ENOSYS : -errno;
}

// New memory; no files yet (ENODEV), no chosen address (EINVAL) and nothing
// executable
std::int32_t map_memory(const Registers &registers)
{
	const auto protection = static_cast<int>(registers.edx);
	if ((protection & PROT_EXEC) != 0) {
		return -EACCES;
	}
	// Linux's flags have the values of QOS's C library
	void *memory = mmap(nullptr, registers.ecx, protection, static_cast<int>(registers.esi), static_cast<int>(registers.edi), 0);
	return memory == MAP_FAILED ? result_of(-1) : static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(memory));
}

// Linux's struct user_desc: a segment for GS (thread-local storage)
struct UserDescriptor {
	std::uint32_t entry_number;	// in the GDT; ANY_ENTRY: a free one, filled in
	std::uint32_t base;
	std::uint32_t limit;
	std::uint32_t flags;
};
constexpr std::uint32_t ANY_ENTRY = 0xFFFFFFFF;

// The program loads entry_number * 8 + 3 into GS itself. QOS has one such
// entry per thread; its limit is always 4GB.
std::int32_t set_thread_area(UserDescriptor &descriptor)
{
	constexpr std::uint32_t SELECTOR_SHIFT = 3;
	static std::uint32_t entry = ANY_ENTRY;	// the same for every thread
	if (descriptor.entry_number != ANY_ENTRY && descriptor.entry_number != entry) {
		return -EINVAL;
	}
	entry = qos::runtime::system_call(qos::syscall::SET_THREAD_BASE, descriptor.base) >> SELECTOR_SHIFT;
	descriptor.entry_number = entry;
	return 0;
}

// Of the program's own segments only (elf_file.cpp mapped them): QKernel
// refuses all other pages, this program's too
std::int32_t protect_memory(const std::uintptr_t address, const std::uint32_t length, const int protection)
{
	if ((protection & PROT_WRITE) != 0 && (protection & PROT_EXEC) != 0) {
		return -EACCES;
	}
	const auto wanted = (protection & PROT_EXEC) != 0 ? qos::syscall::Protection::EXECUTABLE
		: (protection & PROT_WRITE) != 0 ? qos::syscall::Protection::WRITABLE : qos::syscall::Protection::READ_ONLY;
	const auto pages = length / qos::runtime::PAGE_SIZE + (length % qos::runtime::PAGE_SIZE != 0 ? 1 : 0);
	return length == 0 || qos::runtime::protect_pages(address, pages, wanted) ? 0 : -EACCES;
}

std::int32_t not_there(const std::uint32_t number)
{
	static std::bitset<NUMBERS> reported;
	if (number >= NUMBERS || !reported[number]) {
		qos::runtime::println(qos::runtime::stream::err(), "linux: no system call {}", number);
	}
	if (number < NUMBERS) {
		reported.set(number);
	}
	return -LINUX_ENOSYS;
}

} // namespace linux_layer::system_calls::detail

extern "C" [[gnu::used]] std::int32_t linux_system_call(const linux_layer::system_calls::Registers &registers)
{
	namespace calls = linux_layer::system_calls::detail;
	switch (registers.eax) {
	case calls::EXIT:
	case calls::EXIT_GROUP:
		qos::runtime::exit(registers.ebx & 0xFF);
	case calls::WRITE:
		return calls::result_of(write(static_cast<int>(registers.ebx), reinterpret_cast<const void *>(registers.ecx), registers.edx));
	case calls::GETPID:
		return getpid();
	case calls::BRK:
		return 0;	// refused as Linux refuses it: the end stays where it is. C libraries then use mmap
	case calls::MMAP2:
		return calls::map_memory(registers);
	case calls::SET_THREAD_AREA:
		return calls::set_thread_area(*reinterpret_cast<calls::UserDescriptor *>(registers.ebx));
	case calls::MPROTECT:
		return calls::protect_memory(registers.ebx, registers.ecx, static_cast<int>(registers.edx));
	case calls::WRITEV:
		return calls::result_of(writev(static_cast<int>(registers.ebx), reinterpret_cast<const iovec *>(registers.ecx),
			static_cast<int>(registers.edx)));
	case calls::MUNMAP:
		return calls::result_of(munmap(reinterpret_cast<void *>(registers.ebx), registers.ecx));
	default:
		return calls::not_there(registers.eax);
	}
}
