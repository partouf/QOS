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
#include "sockets.h"
#include "waiting.h"
#include "threads.h"
#include "translation.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <bitset>
#include <cerrno>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

#if defined(__x86_64__)
// A system call keeps the program's x87 and SSE registers, which this
// program's code (built for x86_64) uses: kept with FXSAVE64. Registers
// lies at RBP + 8, the address to go back to and the program's RSP behind
// it (QKernel put them there).
asm(R"(
	.globl linux_system_call_entry
	.type linux_system_call_entry, @function
linux_system_call_entry:
	pushfq
	push r9
	push r8
	push r10
	push rdx
	push rsi
	push rdi
	push rax
	push rbp
	mov rbp, rsp
	sub rsp, 512
	and rsp, -16
	fxsave64 [rsp]
	lea rdi, [rbp + 8]
	cld
	call linux_system_call
	fxrstor64 [rsp]
	mov rsp, rbp
	pop rbp
	mov [rsp], rax
	pop rax
	pop rdi
	pop rsi
	pop rdx
	pop r10
	pop r8
	pop r9
	popfq
	pushfq
	pop r11
	mov rcx, [rsp]
	mov rsp, [rsp + 8]
	jmp rcx
)");
#else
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
#endif

namespace linux_layer::system_calls::detail {

#if defined(__x86_64__)
// Linux's numbers (x86_64: arch/x86/entry/syscalls/syscall_64.tbl)
enum Number : std::uint32_t {
	READ = 0,
	WRITE = 1,
	OPEN = 2,
	CLOSE = 3,
	STAT = 4,
	FSTAT = 5,
	LSTAT = 6,
	POLL = 7,
	LSEEK = 8,
	MMAP = 9,
	MPROTECT = 10,
	MUNMAP = 11,
	BRK = 12,
	RT_SIGACTION = 13,
	RT_SIGPROCMASK = 14,
	IOCTL = 16,
	PREAD64 = 17,
	PWRITE64 = 18,
	READV = 19,
	WRITEV = 20,
	MADVISE = 28,
	ACCESS = 21,
	PIPE = 22,
	DUP = 32,
	DUP2 = 33,
	NANOSLEEP = 35,
	GETPID = 39,
	SENDFILE = 40,
	SOCKET = 41,
	CONNECT = 42,
	ACCEPT = 43,
	SENDTO = 44,
	RECVFROM = 45,
	SENDMSG = 46,
	RECVMSG = 47,
	SHUTDOWN = 48,
	BIND = 49,
	LISTEN = 50,
	GETSOCKNAME = 51,
	GETPEERNAME = 52,
	SOCKETPAIR = 53,
	SETSOCKOPT = 54,
	GETSOCKOPT = 55,
	ACCEPT4 = 288,
	RECVMMSG = 299,
	SENDMMSG = 307,
	CREAT = 85,
	SIGALTSTACK = 131,
	CLONE = 56,
	FORK = 57,
	VFORK = 58,
	EXECVE = 59,
	EXIT = 60,
	WAIT4 = 61,
	KILL = 62,
	UNAME = 63,
	FCNTL = 72,
	FSYNC = 74,
	TRUNCATE = 76,
	FTRUNCATE = 77,
	GETCWD = 79,
	CHDIR = 80,
	FCHDIR = 81,
	RENAME = 82,
	MKDIR = 83,
	RMDIR = 84,
	UNLINK = 87,
	READLINK = 89,
	CHMOD = 90,
	FCHMOD = 91,
	CHOWN = 92,
	FCHOWN = 93,
	LCHOWN = 94,
	UMASK = 95,
	GETTIMEOFDAY = 96,
	GETRLIMIT = 97,
	GETRUSAGE = 98,
	SYSINFO = 99,
	GETUID = 102,
	TIME = 201,
	FUTEX = 202,
	RT_SIGTIMEDWAIT = 128,
	TIMER_CREATE = 222,
	TIMER_SETTIME = 223,
	TIMER_GETTIME = 224,
	TIMER_GETOVERRUN = 225,
	TIMER_DELETE = 226,
	SCHED_GETAFFINITY = 204,
	FADVISE64 = 221,
	GETGID = 104,
	GETEUID = 107,
	GETEGID = 108,
	SETPGID = 109,
	GETPPID = 110,
	GETPGRP = 111,
	GETGROUPS = 115,
	RT_SIGSUSPEND = 130,
	PRCTL = 157,
	ARCH_PRCTL = 158,
	GETTID = 186,
	TKILL = 200,
	GETDENTS64 = 217,
	SET_TID_ADDRESS = 218,
	CLOCK_GETTIME = 228,
	CLOCK_NANOSLEEP = 230,
	EXIT_GROUP = 231,
	TGKILL = 234,
	OPENAT = 257,
	MKDIRAT = 258,
	FCHOWNAT = 260,
	NEWFSTATAT = 262,
	UNLINKAT = 263,
	RENAMEAT = 264,
	READLINKAT = 267,
	FCHMODAT = 268,
	FACCESSAT = 269,
	PSELECT6 = 270,
	PPOLL = 271,
	SET_ROBUST_LIST = 273,
	UTIMENSAT = 280,
	FALLOCATE = 285,
	STATFS = 137,
	FSTATFS = 138,
	DUP3 = 292,
	PIPE2 = 293,
	PRLIMIT64 = 302,
	RENAMEAT2 = 316,
	GETRANDOM = 318,
	MEMFD_CREATE = 319,
	STATX = 332,
	RSEQ = 334,
	CLONE3 = 435,
	NUMBERS = 512,	// none from here on
};
#else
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
	POLL = 168,
	PREAD64 = 180,
	PWRITE64 = 181,
	TIME = 13,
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
	PRLIMIT64 = 340,
	MADVISE = 219,
	FUTEX = 240,
	FUTEX_TIME64 = 422,
	RT_SIGTIMEDWAIT = 177,
	RT_SIGTIMEDWAIT_TIME64 = 421,
	TIMER_CREATE = 259,
	TIMER_SETTIME = 260,
	TIMER_GETTIME = 261,
	TIMER_GETOVERRUN = 262,
	TIMER_DELETE = 263,
	CREAT = 8,
	SIGALTSTACK = 186,
	FADVISE64_64 = 272,
	SYSINFO = 116,
	SCHED_GETAFFINITY = 242,
	SOCKETCALL = 102,
	RECVMMSG = 337,
	SENDMMSG = 345,
	SOCKET = 359,
	SOCKETPAIR = 360,
	BIND = 361,
	CONNECT = 362,
	LISTEN = 363,
	ACCEPT4 = 364,
	GETSOCKOPT = 365,
	SETSOCKOPT = 366,
	GETSOCKNAME = 367,
	GETPEERNAME = 368,
	SENDTO = 369,
	SENDMSG = 370,
	RECVFROM = 371,
	RECVMSG = 372,
	SHUTDOWN = 373,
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
	FALLOCATE = 324,
	DUP3 = 330,
	PIPE2 = 331,
	RENAMEAT2 = 353,
	GETRANDOM = 355,
	MEMFD_CREATE = 356,
	STATX = 383,
	RSEQ = 386,
	CLOCK_GETTIME64 = 403,
	CLOCK_NANOSLEEP64 = 407,
	UTIMENSAT64 = 412,
	PSELECT6_TIME64 = 413,
	PPOLL_TIME64 = 414,
	CLONE3 = 435,
	NUMBERS = 512,	// none from here on
};
#endif

constexpr std::uint32_t WORKING_DIRECTORY = 0xFFFFFF9C;	// AT_FDCWD, for the calls without a directory
constexpr std::uint32_t REMOVE_DIRECTORY = 0x200;	// AT_REMOVEDIR
constexpr std::uint32_t NOT_FOLLOWING = 0x100;	// AT_SYMLINK_NOFOLLOW
constexpr std::uint32_t CREATE_WRITE_TRUNCATE = 0x241;	// creat's: O_CREAT | O_WRONLY | O_TRUNC
constexpr std::uint32_t EMPTY_PATH = 0x1000;	// AT_EMPTY_PATH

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
T *to(const std::uintptr_t argument)
{
	return reinterpret_cast<T *>(argument);
}

using waiting::Descriptors;

// tkill, tgkill: to another thread of the program it is queued (threads.h);
// to the calling one, or one that isn't the program's, as kill
std::int32_t signal_thread(const std::int32_t thread, const std::uint32_t signal)
{
	auto *target = linux_layer::threads::with_id(thread);
	if (target != nullptr && target != &linux_layer::threads::current()) {
		if (signal != 0) {
			linux_layer::threads::queue(*target, signal, -6, getpid(), 0);	// SI_TKILL
		}
		return 0;
	}
	return linux_layer::children::send_signal(target != nullptr ? getpid() : thread, signal);
}

// Whether the program rests in this call: what it drew is complete
bool rests(const std::uint32_t number)
{
#if defined(__x86_64__)
	return number == NANOSLEEP || number == CLOCK_NANOSLEEP || number == PSELECT6 || number == POLL || number == PPOLL;
#else
	return number == NANOSLEEP || number == CLOCK_NANOSLEEP || number == CLOCK_NANOSLEEP64
		|| number == PSELECT6 || number == PSELECT6_TIME64 || number == POLL || number == PPOLL_TIME64;
#endif
}

// The system call, carried out with this layer's own GS (a function of its
// own: nothing of it may run before enter_own)
[[gnu::noinline]] std::intptr_t carry_out(const Registers &registers)
{
	namespace calls = linux_layer::system_calls::detail;
	namespace children = linux_layer::children;
	namespace files = linux_layer::files;
	namespace memory = linux_layer::memory;
	namespace process = linux_layer::process;
	namespace sockets = linux_layer::sockets;
	using calls::to;
	using linux_layer::translation::result_of;
	// Linux's names for the arguments: the first in EBX, then ECX, EDX, ESI,
	// EDI and EBP; in a 64-bit program RDI, RSI, RDX, R10, R8 and R9
	const auto [number, a, b, c, d, e, f, flags] = registers;
	linux_layer::framebuffer::look(calls::rests(number));
	switch (number) {
	case calls::EXIT:
		if (linux_layer::threads::end_current()) {
			__builtin_unreachable();	// it doesn't come back
		}
		[[fallthrough]];	// the first thread's: the program's
	case calls::EXIT_GROUP:
		linux_layer::raw_keys::leave();
		qos::runtime::exit(a & 0xFF);
	case calls::EXECVE:
		return linux_layer::execution::run(to<const char>(a), to<const char *const>(b), to<const char *const>(c));

	case calls::READ: return sockets::is_socket(a) ? sockets::read(a, to<void>(b), c) : files::read_from(a, to<void>(b), c);
#if defined(__x86_64__)
	case calls::PREAD64: return files::read_at(a, to<void>(b), c, static_cast<std::int64_t>(d));
	case calls::PWRITE64: return files::write_at(a, to<const void>(b), c, static_cast<std::int64_t>(d));
#else
	case calls::PREAD64: return files::read_at(a, to<void>(b), c, static_cast<std::int64_t>(std::uint64_t{e} << 32 | d));
	case calls::PWRITE64:
		return files::write_at(a, to<const void>(b), c, static_cast<std::int64_t>(std::uint64_t{e} << 32 | d));
#endif
	case calls::WRITE: return sockets::is_socket(a) ? sockets::write(a, to<const void>(b), c) : files::write_to(a, to<const void>(b), c);
	case calls::READV:
		return sockets::is_socket(a) ? sockets::read_parts(a, to<const void>(b), c)
			: result_of(readv(static_cast<int>(a), to<const iovec>(b), static_cast<int>(c)));
	case calls::WRITEV: return sockets::is_socket(a) ? sockets::write_parts(a, to<const void>(b), c) : files::write_parts(a, to<const void>(b), c);
	case calls::OPEN: return files::open_at(calls::WORKING_DIRECTORY, to<const char>(a), b, c);
	case calls::OPENAT: return files::open_at(a, to<const char>(b), c, d);
	case calls::CREAT: return files::open_at(calls::WORKING_DIRECTORY, to<const char>(a), calls::CREATE_WRITE_TRUNCATE, b);
	case calls::CLOSE: return files::close_one(a);
#if defined(__x86_64__)
	case calls::LSEEK: return files::seek(a, static_cast<std::int64_t>(b), c);
#else
	case calls::LSEEK: return files::seek(a, static_cast<std::int32_t>(b), c);
	case calls::LLSEEK: return files::seek_far(a, b, c, to<std::int64_t>(d), e);
#endif
	case calls::ACCESS: return files::access_at(calls::WORKING_DIRECTORY, to<const char>(a), b);
	case calls::FACCESSAT: return files::access_at(a, to<const char>(b), c);
	case calls::READLINK: return files::read_link_at(calls::WORKING_DIRECTORY, to<const char>(a), to<char>(b), c);
	case calls::READLINKAT: return files::read_link_at(a, to<const char>(b), to<char>(c), d);
	case calls::GETDENTS64: return linux_layer::directories::list(static_cast<int>(a), to<char>(b), c);
	case calls::GETCWD: return files::working_directory(to<char>(a), b);
	case calls::CHDIR: return files::change_directory(to<const char>(a));
	case calls::FCHDIR: return files::change_directory(a);
	case calls::STATX: return files::status_at(a, to<const char>(b), c, *to<files::Statx>(e));
#if defined(__x86_64__)
	case calls::STAT: return files::status_at(calls::WORKING_DIRECTORY, to<const char>(a), 0, *to<files::Stat>(b));
	case calls::LSTAT: return files::status_at(calls::WORKING_DIRECTORY, to<const char>(a), calls::NOT_FOLLOWING, *to<files::Stat>(b));
	case calls::FSTAT: return files::status_at(a, "", calls::EMPTY_PATH, *to<files::Stat>(b));
	case calls::NEWFSTATAT: return files::status_at(a, to<const char>(b), d, *to<files::Stat>(c));
#endif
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
#if defined(__x86_64__)
	case calls::UTIMENSAT: return files::touch_at(a, to<const char>(b));
#else
	case calls::UTIMENSAT:
	case calls::UTIMENSAT64: return files::touch_at(a, to<const char>(b));
#endif
	case calls::PIPE: return files::make_pipe(to<std::int32_t>(a), 0);
	case calls::PIPE2: return files::make_pipe(to<std::int32_t>(a), b);
	case calls::MEMFD_CREATE: return files::make_memory(to<const char>(a), b);
	case calls::TRUNCATE: return files::truncate(to<const char>(a), std::uint64_t{b});
	case calls::FTRUNCATE: return files::truncate(a, std::uint64_t{b});
#if defined(__x86_64__)
	case calls::FALLOCATE: return files::allocate(a, b, static_cast<std::int64_t>(c), static_cast<std::int64_t>(d));
	case calls::STATFS: return files::file_system_of(to<const char>(a), *to<files::FileSystemStatus>(b));
	case calls::FSTATFS: return files::file_system_of(static_cast<std::uint32_t>(a), *to<files::FileSystemStatus>(b));
	case calls::CHOWN:
	case calls::LCHOWN:
	case calls::FCHOWN: return calls::change_owner(b, c);
#else
	case calls::TRUNCATE64: return files::truncate(to<const char>(a), std::uint64_t{c} << 32 | b);
	case calls::FTRUNCATE64: return files::truncate(a, std::uint64_t{c} << 32 | b);
	case calls::FALLOCATE:
		return files::allocate(a, b, static_cast<std::int64_t>(std::uint64_t{d} << 32 | c), static_cast<std::int64_t>(std::uint64_t{f} << 32 | e));
	case calls::CHOWN32:
	case calls::LCHOWN32:
	case calls::FCHOWN32: return calls::change_owner(b, c);
#endif
	case calls::FCHOWNAT: return calls::change_owner(c, d);
	case calls::FSYNC: return result_of(fsync(static_cast<int>(a)));
#if defined(__x86_64__)
	case calls::FCNTL: return files::control(a, b, c);
#else
	case calls::FCNTL64: return files::control(a, b, c);
#endif
	case calls::DUP: return files::duplicate(a);
	case calls::DUP2: return files::duplicate_to(a, b, false);
	case calls::DUP3: return a != b ? files::duplicate_to(a, b, c != 0) : -EINVAL;	// its only flag: O_CLOEXEC
	case calls::UMASK: return static_cast<std::int32_t>(umask(a));
#if defined(__x86_64__)
	case calls::SENDFILE: return -EINVAL;	// not for these files: programs then read and write
	case calls::FADVISE64: return 0;	// advice on reading: there is nothing to do with it
#else
	case calls::FADVISE64_64: return 0;
	case calls::SENDFILE64: return -EINVAL;	// not for these files: programs then read and write
#endif
	case calls::IOCTL: return files::device_control(a, b, to<void>(c));

	case calls::BRK: return 0;	// refused as Linux refuses it: the end stays where it is. C libraries then use mmap
#if defined(__x86_64__)
	case calls::MMAP: return memory::map(a, b, c, d, static_cast<std::int32_t>(e), f);
#else
	case calls::MMAP2: return memory::map(a, b, c, d, static_cast<std::int32_t>(e), std::uint64_t{f} * 4096);	// f in pages
#endif
	case calls::MUNMAP: return memory::unmap(a, b);
	case calls::MADVISE: return 0;	// advice on memory: nothing to do with it
	case calls::MPROTECT: return memory::protect(a, b, c);
#if defined(__x86_64__)
	case calls::ARCH_PRCTL: return memory::control_thread_base(a, b);
#else
	case calls::SET_THREAD_AREA: return memory::set_thread_area(*to<memory::UserDescriptor>(a));
#endif

	case calls::GETPID:
		return getpid();
	case calls::GETTID:
		return linux_layer::threads::current().id;
	case calls::SET_TID_ADDRESS:	// cleared at the thread's end
		linux_layer::threads::current().clear_at_end = to<std::int32_t>(a);
		return linux_layer::threads::current().id;
	case calls::FORK:
	case calls::VFORK: return children::copy(registers);
#if defined(__x86_64__)
	case calls::CLONE: return children::clone(registers, a, b, to<std::int32_t>(c), to<std::int32_t>(d), children::thread_base_of(a, e));
#else
	case calls::CLONE: return children::clone(registers, a, b, to<std::int32_t>(c), to<std::int32_t>(e), children::thread_base_of(a, d));
#endif
	case calls::CLONE3: return children::clone3(registers, *to<const children::CloneArguments>(a), b);
#if !defined(__x86_64__)
	case calls::WAITPID:
#endif
	case calls::WAIT4: return children::wait_for(static_cast<std::int32_t>(a), to<std::int32_t>(b), c);
	case calls::KILL: return children::send_signal(static_cast<std::int32_t>(a), b);
	case calls::TKILL: return calls::signal_thread(static_cast<std::int32_t>(a), b);
	case calls::TGKILL: return calls::signal_thread(static_cast<std::int32_t>(b), c);
	case calls::RT_SIGTIMEDWAIT:
		return linux_layer::threads::wait_for_signal(to<const std::uint64_t>(a), to<linux_layer::threads::SignalInformation>(b),
			to<const process::Time>(c));
#if !defined(__x86_64__)
	case calls::RT_SIGTIMEDWAIT_TIME64:
		return linux_layer::threads::wait_for_signal(to<const std::uint64_t>(a), to<linux_layer::threads::SignalInformation>(b),
			to<const process::Time64>(c));
#endif
	case calls::TIMER_CREATE:
		return linux_layer::threads::create_timer(a, to<const linux_layer::threads::SignalEvent>(b), to<std::int32_t>(c));
	case calls::TIMER_SETTIME:
		return linux_layer::threads::set_timer(static_cast<std::int32_t>(a), b, *to<const linux_layer::threads::TimerSetting>(c),
			to<linux_layer::threads::TimerSetting>(d));
	case calls::TIMER_GETTIME:
		return linux_layer::threads::get_timer(static_cast<std::int32_t>(a), *to<linux_layer::threads::TimerSetting>(b));
	case calls::TIMER_GETOVERRUN: return 0;
	case calls::TIMER_DELETE: return linux_layer::threads::delete_timer(static_cast<std::int32_t>(a));
	case calls::SETPGID: return 0;	// no process groups: each program is its own
	case calls::GETPGRP: return getpid();
	case calls::GETPPID: return getppid();
#if defined(__x86_64__)
	case calls::GETGROUPS:	// in none besides its own
	case calls::GETUID:
	case calls::GETGID:
	case calls::GETEUID:
	case calls::GETEGID: return 0;	// QOS has no users: root
#else
	case calls::GETGROUPS32:	// in none besides its own
	case calls::GETUID32:
	case calls::GETGID32:
	case calls::GETEUID32:
	case calls::GETEGID32: return 0;	// QOS has no users: root
	case calls::CLOCK_GETTIME64: return process::clock_time(a, *to<process::Time64>(b));
	case calls::CLOCK_NANOSLEEP64: return process::sleep(a, b, *to<const process::Time64>(c));
	case calls::PSELECT6_TIME64:
		return linux_layer::waiting::select(static_cast<std::int32_t>(a), to<calls::Descriptors>(b), to<calls::Descriptors>(c),
			to<calls::Descriptors>(d), to<const process::Time64>(e));
#endif
	case calls::CLOCK_GETTIME: return process::clock_time(a, *to<process::Time>(b));
	case calls::NANOSLEEP: {
		const linux_layer::threads::Unlocked unlocked;
		return process::sleep(0, 0, *to<const process::Time>(a));
	}
	case calls::CLOCK_NANOSLEEP: {
		const linux_layer::threads::Unlocked unlocked;
		return process::sleep(a, b, *to<const process::Time>(c));
	}
	case calls::PSELECT6:	// these let go of the lock themselves, only while they wait
		return linux_layer::waiting::select(static_cast<std::int32_t>(a), to<calls::Descriptors>(b), to<calls::Descriptors>(c),
			to<calls::Descriptors>(d), to<const process::Time>(e));
	case calls::POLL: return linux_layer::waiting::poll(to<pollfd>(a), b, static_cast<std::int32_t>(c));
#if defined(__x86_64__)
	case calls::PPOLL: return linux_layer::waiting::poll(to<pollfd>(a), b, to<const process::Time>(c));
#else
	case calls::PPOLL_TIME64: return linux_layer::waiting::poll(to<pollfd>(a), b, to<const process::Time64>(c));
#endif
	case calls::TIME: return process::seconds(to<std::intptr_t>(a));
	case calls::FUTEX: return linux_layer::waiting::futex(to<const std::uint32_t>(a), b, c, to<const process::Time>(d));
#if !defined(__x86_64__)
	case calls::FUTEX_TIME64: return linux_layer::waiting::futex(to<const std::uint32_t>(a), b, c, to<const process::Time64>(d));
#endif
	case calls::SYSINFO: return process::system_info(*to<process::SystemInfo>(a));
	case calls::SCHED_GETAFFINITY: return process::affinity(b, to<void>(c));
	case calls::SOCKET: return sockets::open(a, b, c);
	case calls::SOCKETPAIR: return sockets::pair(a, b, c, to<std::int32_t>(d));
	case calls::BIND: return sockets::bind(a, to<const void>(b), c);
	case calls::CONNECT: return sockets::connect(a, to<const void>(b), c);
	case calls::LISTEN: return sockets::listen(a, b);
	case calls::ACCEPT4: return sockets::accept(a, to<void>(b), to<std::uint32_t>(c), d);
	case calls::GETSOCKOPT: return sockets::get_option(a, b, c, to<void>(d), to<std::uint32_t>(e));
	case calls::SETSOCKOPT: return sockets::set_option(a, b, c, to<const void>(d), e);
	case calls::GETSOCKNAME: return sockets::own_name(a, to<void>(b), to<std::uint32_t>(c));
	case calls::GETPEERNAME: return sockets::peer_name(a, to<void>(b), to<std::uint32_t>(c));
	case calls::SENDTO: return sockets::send_to(a, to<const void>(b), c, d, to<const void>(e), f);
	case calls::RECVFROM: return sockets::receive_from(a, to<void>(b), c, d, to<void>(e), to<std::uint32_t>(f));
	case calls::SENDMSG: return sockets::send_message(a, to<const void>(b), c);
	case calls::RECVMSG: return sockets::receive_message(a, to<void>(b), c);
	case calls::SENDMMSG: return sockets::send_messages(a, to<void>(b), c, d);
	case calls::RECVMMSG: return sockets::receive_messages(a, to<void>(b), c, d);
	case calls::SHUTDOWN: return sockets::shut_down(a, b);
#if defined(__x86_64__)
	case calls::ACCEPT: return sockets::accept(a, to<void>(b), to<std::uint32_t>(c), 0);
#else
	case calls::SOCKETCALL: return sockets::socket_call(a, to<const std::uintptr_t>(b));
#endif
	case calls::GETRUSAGE: return process::usage(static_cast<std::int32_t>(a), to<process::Usage>(b));
	case calls::GETTIMEOFDAY: return process::time_of_day(to<process::Time>(a));
	case calls::RT_SIGACTION: return process::signal_action(a, to<const process::SignalAction>(b), to<process::SignalAction>(c));
	case calls::RT_SIGSUSPEND: return children::wait_for_signal();
	case calls::RT_SIGPROCMASK: return 0;	// no signal comes
	case calls::SIGALTSTACK: return process::alternate_stack(to<process::SignalStack>(b));
	case calls::UNAME: return process::system_name(*to<process::SystemName>(a));
	case calls::PRCTL: return process::control(a);
	case calls::GETRANDOM: return process::random(to<void>(a), b);
#if defined(__x86_64__)
	case calls::GETRLIMIT: return process::limit(a, *to<process::Limit>(b));
#else
	case calls::UGETRLIMIT: return process::limit(a, *to<process::Limit>(b));
#endif
	case calls::PRLIMIT64: return process::limit(static_cast<std::int32_t>(a), b, to<const process::Limit64>(c), to<process::Limit64>(d));
	case calls::SET_ROBUST_LIST: return 0;	// for the locks of a thread that dies: there is one thread
	case calls::RSEQ: return -linux_layer::translation::linux_error(ENOSYS);	// C libraries do without
	default: return calls::not_there(number);
	}
}

} // namespace linux_layer::system_calls::detail

extern "C" [[gnu::used]] std::intptr_t linux_system_call(const linux_layer::system_calls::Registers &registers)
{
	linux_layer::memory::enter_own();
	linux_layer::threads::lock();
	const auto result = linux_layer::system_calls::detail::carry_out(registers);
	linux_layer::threads::deliver_pending();
	linux_layer::threads::unlock();
	linux_layer::memory::leave_to_program();
	return result;
}
