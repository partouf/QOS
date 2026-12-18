// The Linux system calls of the program this one runs (system_calls.h):
// each done with what QOS has (libposix, the modules). One that isn't there
// is ENOSYS, and reported once.
#include "system_calls.h"
#include "children.h"
#include "directories.h"
#include "execution.h"
#include "files.h"
#include "framebuffer.h"
#include "memory.h"
#include "process.h"
#include "raw_keys.h"
#include "waiting.h"
#include "translation.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <bitset>
#include <cerrno>
#include <sys/stat.h>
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
	FORK = 2,
	READ = 3,
	WRITE = 4,
	OPEN = 5,
	CLOSE = 6,
	WAITPID = 7,
	UNLINK = 10,
	EXECVE = 11,
	CHDIR = 12,
	CHMOD = 15,
	LSEEK = 19,
	GETPID = 20,
	ACCESS = 33,
	KILL = 37,
	RENAME = 38,
	MKDIR = 39,
	RMDIR = 40,
	DUP = 41,
	PIPE = 42,
	BRK = 45,
	IOCTL = 54,
	SETPGID = 57,
	UMASK = 60,
	DUP2 = 63,
	GETPPID = 64,
	GETPGRP = 65,
	GETRUSAGE = 77,
	GETTIMEOFDAY = 78,
	READLINK = 85,
	MUNMAP = 91,
	TRUNCATE = 92,
	FTRUNCATE = 93,
	FCHMOD = 94,
	WAIT4 = 114,
	FSYNC = 118,
	CLONE = 120,
	UNAME = 122,
	MPROTECT = 125,
	FCHDIR = 133,
	LLSEEK = 140,
	READV = 145,
	WRITEV = 146,
	NANOSLEEP = 162,
	PRCTL = 172,
	RT_SIGACTION = 174,
	RT_SIGPROCMASK = 175,
	RT_SIGSUSPEND = 179,
	GETCWD = 183,
	VFORK = 190,
	UGETRLIMIT = 191,
	MMAP2 = 192,
	TRUNCATE64 = 193,
	FTRUNCATE64 = 194,
	LCHOWN32 = 198,
	GETUID32 = 199,
	GETGID32 = 200,
	GETEUID32 = 201,
	GETEGID32 = 202,
	GETGROUPS32 = 205,
	FCHOWN32 = 207,
	CHOWN32 = 212,
	GETDENTS64 = 220,
	FCNTL64 = 221,
	GETTID = 224,
	TKILL = 238,
	SENDFILE64 = 239,
	SET_THREAD_AREA = 243,
	EXIT_GROUP = 252,
	SET_TID_ADDRESS = 258,
	CLOCK_GETTIME = 265,
	CLOCK_NANOSLEEP = 267,
	TGKILL = 270,
	OPENAT = 295,
	MKDIRAT = 296,
	FCHOWNAT = 298,
	UNLINKAT = 301,
	RENAMEAT = 302,
	READLINKAT = 305,
	PSELECT6 = 308,
	FCHMODAT = 306,
	FACCESSAT = 307,
	SET_ROBUST_LIST = 311,
	UTIMENSAT = 320,
	DUP3 = 330,
	PIPE2 = 331,
	RENAMEAT2 = 353,
	GETRANDOM = 355,
	STATX = 383,
	RSEQ = 386,
	CLOCK_GETTIME64 = 403,
	CLOCK_NANOSLEEP64 = 407,
	UTIMENSAT64 = 412,
	PSELECT6_TIME64 = 413,
	CLONE3 = 435,
	NUMBERS = 512,	// none from here on
};

constexpr std::uint32_t WORKING_DIRECTORY = 0xFFFFFF9C;	// AT_FDCWD, for the calls without a directory
constexpr std::uint32_t REMOVE_DIRECTORY = 0x200;	// AT_REMOVEDIR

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

// Every file is root's here (files.cpp), which can't be changed
std::int32_t change_owner(const std::uint32_t user, const std::uint32_t group)
{
	constexpr std::uint32_t AS_IT_IS = 0xFFFFFFFF;
	return (user == 0 || user == AS_IT_IS) && (group == 0 || group == AS_IT_IS) ? 0 : -EPERM;
}

// An argument that is an address, as what it leads to
template <typename T>
T *to(const std::uint32_t argument)
{
	return reinterpret_cast<T *>(argument);
}

using waiting::Descriptors;

// Whether the program rests in this call: what it drew is complete
bool rests(const std::uint32_t number)
{
	return number == NANOSLEEP || number == CLOCK_NANOSLEEP || number == CLOCK_NANOSLEEP64
		|| number == PSELECT6 || number == PSELECT6_TIME64;
}

// The system call, carried out with this layer's own GS (a function of its
// own: nothing of it may run before enter_own)
[[gnu::noinline]] std::int32_t carry_out(const Registers &registers)
{
	namespace calls = linux_layer::system_calls::detail;
	namespace children = linux_layer::children;
	namespace files = linux_layer::files;
	namespace memory = linux_layer::memory;
	namespace process = linux_layer::process;
	using calls::to;
	using linux_layer::translation::result_of;
	// Linux's names for the arguments: the first in EBX, then ECX, EDX, ESI,
	// EDI and EBP
	const auto [number, a, b, c, d, e, f, flags] = registers;
	linux_layer::framebuffer::look(calls::rests(number));
	switch (number) {
	case calls::EXIT:
	case calls::EXIT_GROUP:
		linux_layer::raw_keys::leave();
		qos::runtime::exit(a & 0xFF);
	case calls::EXECVE:
		return linux_layer::execution::run(to<const char>(a), to<const char *const>(b), to<const char *const>(c));

	case calls::READ: return files::read_from(a, to<void>(b), c);
	case calls::WRITE: return files::write_to(a, to<const void>(b), c);
	case calls::READV: return result_of(readv(static_cast<int>(a), to<const iovec>(b), static_cast<int>(c)));
	case calls::WRITEV: return files::write_parts(a, to<const void>(b), c);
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
	case calls::MKDIR: return files::make_directory_at(calls::WORKING_DIRECTORY, to<const char>(a), b);
	case calls::MKDIRAT: return files::make_directory_at(a, to<const char>(b), c);
	case calls::RENAME: return files::rename_at(calls::WORKING_DIRECTORY, to<const char>(a), calls::WORKING_DIRECTORY, to<const char>(b));
	case calls::RENAMEAT: return files::rename_at(a, to<const char>(b), c, to<const char>(d));
	case calls::RENAMEAT2: return e == 0 ? files::rename_at(a, to<const char>(b), c, to<const char>(d)) : -EINVAL;
	case calls::UNLINK: return files::remove_at(calls::WORKING_DIRECTORY, to<const char>(a), 0);
	case calls::UNLINKAT: return files::remove_at(a, to<const char>(b), c);
	case calls::RMDIR: return files::remove_at(calls::WORKING_DIRECTORY, to<const char>(a), calls::REMOVE_DIRECTORY);
	case calls::CHMOD: return files::change_mode_at(calls::WORKING_DIRECTORY, to<const char>(a), b);
	case calls::FCHMODAT: return files::change_mode_at(a, to<const char>(b), c);
	case calls::FCHMOD: return result_of(fchmod(static_cast<int>(a), b));
	case calls::UTIMENSAT:
	case calls::UTIMENSAT64: return files::touch_at(a, to<const char>(b));
	case calls::PIPE: return files::make_pipe(to<std::int32_t>(a), 0);
	case calls::PIPE2: return files::make_pipe(to<std::int32_t>(a), b);
	case calls::TRUNCATE: return files::truncate(to<const char>(a), std::uint64_t{b});
	case calls::FTRUNCATE: return files::truncate(a, std::uint64_t{b});
	case calls::TRUNCATE64: return files::truncate(to<const char>(a), std::uint64_t{c} << 32 | b);
	case calls::FTRUNCATE64: return files::truncate(a, std::uint64_t{c} << 32 | b);
	case calls::CHOWN32:
	case calls::LCHOWN32:
	case calls::FCHOWN32: return calls::change_owner(b, c);
	case calls::FCHOWNAT: return calls::change_owner(c, d);
	case calls::FSYNC: return result_of(fsync(static_cast<int>(a)));
	case calls::FCNTL64: return files::control(a, b, c);
	case calls::DUP: return files::duplicate(a);
	case calls::DUP2: return files::duplicate_to(a, b, false);
	case calls::DUP3: return a != b ? files::duplicate_to(a, b, c != 0) : -EINVAL;	// its only flag: O_CLOEXEC
	case calls::UMASK: return static_cast<std::int32_t>(umask(a));
	case calls::SENDFILE64: return -EINVAL;	// not for these files: programs then read and write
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
	case calls::FORK:
	case calls::VFORK: return children::copy(registers);
	case calls::CLONE: return children::clone(registers, a, b, to<std::int32_t>(c), to<std::int32_t>(e));
	case calls::CLONE3: return children::clone3(registers, *to<const children::CloneArguments>(a), b);
	case calls::WAITPID:
	case calls::WAIT4: return children::wait_for(static_cast<std::int32_t>(a), to<std::int32_t>(b), c);
	case calls::KILL:
	case calls::TKILL: return children::send_signal(static_cast<std::int32_t>(a), b);
	case calls::TGKILL: return children::send_signal(static_cast<std::int32_t>(b), c);
	case calls::SETPGID: return 0;	// no process groups: each program is its own
	case calls::GETPGRP: return getpid();
	case calls::GETPPID: return getppid();
	case calls::GETGROUPS32:	// in none besides its own
	case calls::GETUID32:
	case calls::GETGID32:
	case calls::GETEUID32:
	case calls::GETEGID32: return 0;	// QOS has no users: root
	case calls::CLOCK_GETTIME: return process::clock_time(a, *to<process::Time32>(b));
	case calls::CLOCK_GETTIME64: return process::clock_time(a, *to<process::Time64>(b));
	case calls::NANOSLEEP: return process::sleep(0, 0, *to<const process::Time32>(a));
	case calls::CLOCK_NANOSLEEP: return process::sleep(a, b, *to<const process::Time32>(c));
	case calls::CLOCK_NANOSLEEP64: return process::sleep(a, b, *to<const process::Time64>(c));
	case calls::PSELECT6:
		return linux_layer::waiting::select(static_cast<std::int32_t>(a), to<calls::Descriptors>(b), to<calls::Descriptors>(c),
			to<calls::Descriptors>(d), to<const process::Time32>(e));
	case calls::PSELECT6_TIME64:
		return linux_layer::waiting::select(static_cast<std::int32_t>(a), to<calls::Descriptors>(b), to<calls::Descriptors>(c),
			to<calls::Descriptors>(d), to<const process::Time64>(e));
	case calls::GETRUSAGE: return process::usage(static_cast<std::int32_t>(a), to<process::Usage>(b));
	case calls::GETTIMEOFDAY: return process::time_of_day(to<process::Time32>(a));
	case calls::RT_SIGACTION: return process::signal_action(a, to<const process::SignalAction>(b), to<process::SignalAction>(c));
	case calls::RT_SIGSUSPEND: return children::wait_for_signal();
	case calls::RT_SIGPROCMASK: return 0;	// no signal comes
	case calls::UNAME: return process::system_name(*to<process::SystemName>(a));
	case calls::PRCTL: return process::control(a);
	case calls::GETRANDOM: return process::random(to<void>(a), b);
	case calls::UGETRLIMIT: return process::limit(a, *to<process::Limit>(b));
	case calls::SET_ROBUST_LIST: return 0;	// for the locks of a thread that dies: there is one thread
	case calls::RSEQ: return -linux_layer::translation::linux_error(ENOSYS);	// C libraries do without
	default: return calls::not_there(number);
	}
}

} // namespace linux_layer::system_calls::detail

extern "C" [[gnu::used]] std::int32_t linux_system_call(const linux_layer::system_calls::Registers &registers)
{
	linux_layer::memory::enter_own();
	const auto result = linux_layer::system_calls::detail::carry_out(registers);
	linux_layer::memory::leave_to_program();
	return result;
}
