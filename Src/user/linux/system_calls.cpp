// The Linux system calls of the program this one runs (system_calls.h):
// each done with what QOS has (libposix, the modules). One that isn't there
// is ENOSYS, and reported once.
#include "system_calls.h"
#include "directories.h"
#include "files.h"
#include "memory.h"
#include "process.h"
#include "translation.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <bitset>
#include <cerrno>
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

// Linux's numbers (i386: arch/x86/entry/syscalls/syscall_32.tbl)
enum Number : std::uint32_t {
	EXIT = 1,
	READ = 3,
	WRITE = 4,
	OPEN = 5,
	CLOSE = 6,
	CHDIR = 12,
	LSEEK = 19,
	GETPID = 20,
	ACCESS = 33,
	BRK = 45,
	IOCTL = 54,
	READLINK = 85,
	MUNMAP = 91,
	MPROTECT = 125,
	FCHDIR = 133,
	LLSEEK = 140,
	READV = 145,
	WRITEV = 146,
	GETCWD = 183,
	UGETRLIMIT = 191,
	MMAP2 = 192,
	GETUID32 = 199,
	GETGID32 = 200,
	GETEUID32 = 201,
	GETEGID32 = 202,
	GETDENTS64 = 220,
	GETTID = 224,
	SET_THREAD_AREA = 243,
	EXIT_GROUP = 252,
	SET_TID_ADDRESS = 258,
	CLOCK_GETTIME = 265,
	OPENAT = 295,
	READLINKAT = 305,
	FACCESSAT = 307,
	SET_ROBUST_LIST = 311,
	GETRANDOM = 355,
	STATX = 383,
	RSEQ = 386,
	CLOCK_GETTIME64 = 403,
	NUMBERS = 512,	// none from here on
};

constexpr std::uint32_t WORKING_DIRECTORY = 0xFFFFFF9C;	// AT_FDCWD, for the calls without a directory

std::int32_t not_there(const std::uint32_t number)
{
	static std::bitset<NUMBERS> reported;
	if (number >= NUMBERS || !reported[number]) {
		qos::runtime::println(qos::runtime::stream::err(), "linux: no system call {}", number);
	}
	if (number < NUMBERS) {
		reported.set(number);
	}
	return -translation::linux_error(ENOSYS);
}

// An argument that is an address, as what it leads to
template <typename T>
T *to(const std::uint32_t argument)
{
	return reinterpret_cast<T *>(argument);
}

} // namespace linux_layer::system_calls::detail

extern "C" [[gnu::used]] std::int32_t linux_system_call(const linux_layer::system_calls::Registers &registers)
{
	namespace calls = linux_layer::system_calls::detail;
	namespace files = linux_layer::files;
	namespace memory = linux_layer::memory;
	namespace process = linux_layer::process;
	using calls::to;
	using linux_layer::translation::result_of;
	// Linux's names for the arguments: the first in EBX, then ECX, EDX, ESI,
	// EDI and EBP
	const auto [number, a, b, c, d, e, f, flags] = registers;
	switch (number) {
	case calls::EXIT:
	case calls::EXIT_GROUP:
		qos::runtime::exit(a & 0xFF);

	case calls::READ: return files::read_from(a, to<void>(b), c);
	case calls::WRITE: return result_of(write(static_cast<int>(a), to<const void>(b), c));
	case calls::READV: return result_of(readv(static_cast<int>(a), to<const iovec>(b), static_cast<int>(c)));
	case calls::WRITEV: return result_of(writev(static_cast<int>(a), to<const iovec>(b), static_cast<int>(c)));
	case calls::OPEN: return files::open_at(calls::WORKING_DIRECTORY, to<const char>(a), b, c);
	case calls::OPENAT: return files::open_at(a, to<const char>(b), c, d);
	case calls::CLOSE: return files::close_one(a);
	case calls::LSEEK: return files::seek(a, static_cast<std::int32_t>(b), c);
	case calls::LLSEEK: return files::seek_far(a, b, c, to<std::int64_t>(d), e);
	case calls::ACCESS: return files::access_at(calls::WORKING_DIRECTORY, to<const char>(a), b);
	case calls::FACCESSAT: return files::access_at(a, to<const char>(b), c);
	case calls::READLINK: return files::read_link_at(calls::WORKING_DIRECTORY, to<const char>(a), to<char>(b), c);
	case calls::READLINKAT: return files::read_link_at(a, to<const char>(b), to<char>(c), d);
	case calls::GETDENTS64: return linux_layer::directories::list(static_cast<int>(a), to<char>(b), c);
	case calls::GETCWD: return files::working_directory(to<char>(a), b);
	case calls::CHDIR: return files::change_directory(to<const char>(a));
	case calls::FCHDIR: return files::change_directory(a);
	case calls::STATX: return files::status_at(a, to<const char>(b), c, *to<files::Statx>(e));
	case calls::IOCTL: return files::device_control(a, b, to<void>(c));

	case calls::BRK: return 0;	// refused as Linux refuses it: the end stays where it is. C libraries then use mmap
	case calls::MMAP2: return memory::map(b, c, d, e);
	case calls::MUNMAP: return memory::unmap(a, b);
	case calls::MPROTECT: return memory::protect(a, b, c);
	case calls::SET_THREAD_AREA: return memory::set_thread_area(*to<memory::UserDescriptor>(a));

	case calls::GETPID:
	case calls::GETTID:
	case calls::SET_TID_ADDRESS:	// the address is for a thread's end: there is one thread, the program
		return getpid();
	case calls::GETUID32:
	case calls::GETGID32:
	case calls::GETEUID32:
	case calls::GETEGID32: return 0;	// QOS has no users: root
	case calls::CLOCK_GETTIME: return process::clock_time(a, *to<process::Time32>(b));
	case calls::CLOCK_GETTIME64: return process::clock_time(a, *to<process::Time64>(b));
	case calls::GETRANDOM: return process::random(to<void>(a), b);
	case calls::UGETRLIMIT: return process::limit(a, *to<process::Limit>(b));
	case calls::SET_ROBUST_LIST: return 0;	// for the locks of a thread that dies: there is one thread
	case calls::RSEQ: return -linux_layer::translation::linux_error(ENOSYS);	// C libraries do without
	default: return calls::not_there(number);
	}
}
