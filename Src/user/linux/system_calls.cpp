// The Linux system calls of the program this one runs (system_calls.h):
// each done with what QOS has (libposix, the modules). One that isn't there
// is ENOSYS, and reported once.
#include "system_calls.h"
#include "detail/system_call_numbers.h"
#include "children.h"
#include "directories.h"
#include "events.h"
#include "execution.h"
#include "files.h"
#include "framebuffer.h"
#include "memory.h"
#include "perf_events.h"
#include "process.h"
#include "raw_keys.h"
#include "sockets.h"
#include "waiting.h"
#include "threads.h"
#include "tracing.h"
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
// A system call runs on this layer's stack for the thread (threads.h,
// EntryStack, GS's base points at its bounds), not the program's: Go's
// goroutine stacks are 2KB, and the calls below go deeper. Already on it (a
// signal handler's call, process.cpp) it stays where it is. Only the flags
// and RAX go on the program's stack, below the two words QKernel put there
// (the address to go back to and the program's RSP); they are copied over,
// so the frame on the entry stack is as children::Frame has it. A system
// call keeps the program's x87 and SSE registers, which this program's code
// (built for x86_64) uses: kept with FXSAVE64. Registers lies at RBP + 48,
// CalleeSaved below it from RBP (RBP's own first).
asm(R"(
	.globl linux_system_call_entry
	.type linux_system_call_entry, @function
linux_system_call_entry:
	pushfq
	push rax
	mov rax, rsp
	cmp rax, qword ptr gs:[0]
	jb 1f
	cmp rax, qword ptr gs:[8]
	jb 2f
1:	mov rsp, qword ptr gs:[8]
2:	push qword ptr [rax + 24]
	push qword ptr [rax + 16]
	push qword ptr [rax + 8]
	mov rax, qword ptr [rax]
	push r9
	push r8
	push r10
	push rdx
	push rsi
	push rdi
	push rax
	push rbx
	push r12
	push r13
	push r14
	push r15
	push rbp
	mov rbp, rsp
	sub rsp, 512
	and rsp, -16
	fxsave64 [rsp]
	lea rdi, [rbp + 48]
	cld
	call linux_system_call
	fxrstor64 [rsp]
	mov rsp, rbp
	pop rbp
	pop r15
	pop r14
	pop r13
	pop r12
	pop rbx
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
	.globl linux_system_call_entry_end
linux_system_call_entry_end:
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

constexpr std::uint32_t NOT_FOLLOWED = 0x100;	// AT_SYMLINK_NOFOLLOW, as Linux has it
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

// How long a timeout is
template <typename Time>
linux_layer::framebuffer::Rest rest_for(const Time *const timeout)
{
	namespace framebuffer = linux_layer::framebuffer;
	if (timeout == nullptr) {
		return framebuffer::Rest::LONG;
	}
	const auto nanoseconds = static_cast<std::int64_t>(timeout->seconds) * 1000000000 + timeout->nanoseconds;
	return nanoseconds >= framebuffer::LONG_REST ? framebuffer::Rest::LONG : framebuffer::Rest::SHORT;
}
linux_layer::framebuffer::Rest rest_for(const std::int32_t milliseconds)
{
	namespace framebuffer = linux_layer::framebuffer;
	return milliseconds < 0 || std::int64_t{milliseconds} * 1000000 >= framebuffer::LONG_REST ? framebuffer::Rest::LONG
		: framebuffer::Rest::SHORT;
}

// Whether the program rests in this call, and how long: what it drew is complete
linux_layer::framebuffer::Rest rest_of(const Registers &registers)
{
	namespace process = linux_layer::process;
	constexpr std::uintptr_t AT_A_TIME = 1;	// clock_nanosleep's TIMER_ABSTIME
	const auto [number, a, b, c, d, e, f, flags] = registers;
	switch (number) {
	case NANOSLEEP: return rest_for(to<const process::Time>(a));
	case CLOCK_NANOSLEEP:
		return (b & AT_A_TIME) != 0 ? linux_layer::framebuffer::Rest::LONG : rest_for(to<const process::Time>(c));
	case PSELECT6: return rest_for(to<const process::Time>(e));
	case POLL: return rest_for(static_cast<std::int32_t>(c));
	case EPOLL_WAIT:
	case EPOLL_PWAIT: return rest_for(static_cast<std::int32_t>(d));
	case EPOLL_PWAIT2: return rest_for(to<const process::Time64>(d));
#if defined(__x86_64__)
	case PPOLL: return rest_for(to<const process::Time>(c));
#else
	case CLOCK_NANOSLEEP64:
		return (b & AT_A_TIME) != 0 ? linux_layer::framebuffer::Rest::LONG : rest_for(to<const process::Time64>(c));
	case PSELECT6_TIME64: return rest_for(to<const process::Time64>(e));
	case PPOLL_TIME64: return rest_for(to<const process::Time64>(c));
#endif
	default: return linux_layer::framebuffer::Rest::NONE;
	}
}

// Whether a path the call takes is a null pointer (EFAULT, as Linux has
// it; mplayer opens its configuration so without HOME). utimensat's may be
// null: then it is the descriptor's.
bool has_null_path(const Registers &registers)
{
	const auto [number, a, b, c, d, e, f, flags] = registers;
	switch (number) {
	case EXECVE:
	case OPEN:
	case CREAT:
	case ACCESS:
	case READLINK:
	case CHDIR:
	case MKDIR:
	case UNLINK:
	case RMDIR:
	case CHMOD:
	case MEMFD_CREATE:
	case TRUNCATE:
#if defined(__x86_64__)
	case STAT:
	case LSTAT:
	case STATFS:
#else
	case TRUNCATE64:
#endif
		return a == 0;
	case RENAME: return a == 0 || b == 0;
	case OPENAT:
	case FACCESSAT:
	case FACCESSAT2:
	case READLINKAT:
	case STATX:
	case MKDIRAT:
	case UNLINKAT:
	case FCHMODAT:
#if defined(__x86_64__)
	case NEWFSTATAT:
#endif
		return b == 0;
	case RENAMEAT:
	case RENAMEAT2: return b == 0 || d == 0;
	default: return false;
	}
}

// The system call, carried out with this layer's own GS (a function of its
// own: nothing of it may run before enter_own)
[[gnu::noinline]] std::intptr_t carry_out(const Registers &registers)
{
	namespace calls = linux_layer::system_calls::detail;
	namespace children = linux_layer::children;
	namespace events = linux_layer::events;
	namespace files = linux_layer::files;
	namespace memory = linux_layer::memory;
	namespace process = linux_layer::process;
	namespace sockets = linux_layer::sockets;
	using calls::to;
	using linux_layer::translation::result_of;
	// Linux's names for the arguments: the first in EBX, then ECX, EDX, ESI,
	// EDI and EBP; in a 64-bit program RDI, RSI, RDX, R10, R8 and R9
	const auto [number, a, b, c, d, e, f, flags] = registers;
	linux_layer::framebuffer::look(calls::rest_of(registers));
	if (calls::has_null_path(registers)) {
		return -EFAULT;
	}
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
#if defined(__x86_64__)
	case calls::PREADV: return files::read_parts_at(a, to<const void>(b), c, static_cast<std::int64_t>(d), 0, false);
	case calls::PWRITEV: return files::write_parts_at(a, to<const void>(b), c, static_cast<std::int64_t>(d), 0, false);
	case calls::PREADV2: return files::read_parts_at(a, to<const void>(b), c, static_cast<std::int64_t>(d), f, true);
	case calls::PWRITEV2: return files::write_parts_at(a, to<const void>(b), c, static_cast<std::int64_t>(d), f, true);
#else
	case calls::PREADV:
		return files::read_parts_at(a, to<const void>(b), c, static_cast<std::int64_t>(std::uint64_t{e} << 32 | d), 0, false);
	case calls::PWRITEV:
		return files::write_parts_at(a, to<const void>(b), c, static_cast<std::int64_t>(std::uint64_t{e} << 32 | d), 0, false);
	case calls::PREADV2:
		return files::read_parts_at(a, to<const void>(b), c, static_cast<std::int64_t>(std::uint64_t{e} << 32 | d), f, true);
	case calls::PWRITEV2:
		return files::write_parts_at(a, to<const void>(b), c, static_cast<std::int64_t>(std::uint64_t{e} << 32 | d), f, true);
#endif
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
	// its flags (AT_EACCESS, AT_SYMLINK_NOFOLLOW) change nothing: one user, the
	// rights are the file's own
	case calls::FACCESSAT2: return files::access_at(a, to<const char>(b), c);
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
	// The disk's file systems store no links: libposix's answer (EPERM, as
	// Linux's on a file system without them, such as vfat)
	case calls::LINK: return translation::result_of(link(to<const char>(a), to<const char>(b)));
	case calls::SYMLINK: return translation::result_of(symlink(to<const char>(a), to<const char>(b)));
	case calls::LINKAT:
		return translation::result_of(linkat(translation::directory(a), to<const char>(b), translation::directory(c),
			to<const char>(d), static_cast<int>(e)));
	case calls::SYMLINKAT:
		return translation::result_of(symlinkat(to<const char>(a), translation::directory(b), to<const char>(c)));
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
	case calls::CHOWN: return files::change_owner_at(calls::WORKING_DIRECTORY, to<const char>(a), b, c, 0);
	case calls::LCHOWN: return files::change_owner_at(calls::WORKING_DIRECTORY, to<const char>(a), b, c, calls::NOT_FOLLOWED);
	case calls::FCHOWN: return files::change_owner_at(a, nullptr, b, c, 0);
#else
	case calls::TRUNCATE64: return files::truncate(to<const char>(a), std::uint64_t{c} << 32 | b);
	case calls::FTRUNCATE64: return files::truncate(a, std::uint64_t{c} << 32 | b);
	case calls::FALLOCATE:
		return files::allocate(a, b, static_cast<std::int64_t>(std::uint64_t{d} << 32 | c), static_cast<std::int64_t>(std::uint64_t{f} << 32 | e));
	case calls::CHOWN32: return files::change_owner_at(calls::WORKING_DIRECTORY, to<const char>(a), b, c, 0);
	case calls::LCHOWN32: return files::change_owner_at(calls::WORKING_DIRECTORY, to<const char>(a), b, c, calls::NOT_FOLLOWED);
	case calls::FCHOWN32: return files::change_owner_at(a, nullptr, b, c, 0);
#endif
	case calls::FCHOWNAT: return files::change_owner_at(a, to<const char>(b), c, d, e);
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
	case calls::MREMAP: return memory::remap(a, b, c, d, e);
	case calls::MINCORE: return memory::residence(a, b, to<unsigned char>(c));
	case calls::MSYNC: return 0;	// nothing goes back to a file (MAP_SHARED and writable: refused)
	case calls::EPOLL_CREATE: return static_cast<std::int32_t>(a) > 0 ? events::create_epoll(0) : -EINVAL;
	case calls::EPOLL_CREATE1: return events::create_epoll(a);
	case calls::EPOLL_CTL: return events::control_epoll(static_cast<std::int32_t>(a), b, static_cast<std::int32_t>(c), to<void>(d));
	case calls::EVENTFD: return events::create_counter(a, 0);
	case calls::EVENTFD2: return events::create_counter(a, b);
	case calls::PERF_EVENT_OPEN:
		return perf_events::open(to<const void>(a), static_cast<std::int32_t>(b), static_cast<std::int32_t>(c),
			static_cast<std::int32_t>(d), e);
	case calls::CLOSE_RANGE: return files::close_range(a, b, c);
	case calls::EPOLL_WAIT:	// these let go of the lock themselves, only while they wait
	case calls::EPOLL_PWAIT:	// (its signal mask isn't looked at)
		return linux_layer::waiting::epoll_wait(static_cast<std::int32_t>(a), to<void>(b), static_cast<std::int32_t>(c),
			static_cast<std::int32_t>(d));
	case calls::EPOLL_PWAIT2:
		return linux_layer::waiting::epoll_wait(static_cast<std::int32_t>(a), to<void>(b), static_cast<std::int32_t>(c),
			to<const process::Time64>(d));
	case calls::MADVISE: return memory::advise(a, b, c);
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
	case calls::SETITIMER:
		return linux_layer::threads::set_interval_timer(a, to<const linux_layer::threads::IntervalTimer>(b),
			to<linux_layer::threads::IntervalTimer>(c));
	case calls::GETITIMER: return linux_layer::threads::get_interval_timer(a, *to<linux_layer::threads::IntervalTimer>(b));
	case calls::ALARM: return linux_layer::threads::alarm_after(a);
	case calls::SETPGID: return 0;	// no process groups: each program is its own
	case calls::GETPGRP: return getpid();
	// sessions as process groups: each program its own, led by itself
	case calls::SETSID: return getpid();
	case calls::GETPGID:
	case calls::GETSID: return a == 0 ? getpid() : static_cast<std::int32_t>(a);
	case calls::GETPPID: return getppid();
#if defined(__x86_64__)
	case calls::GETGROUPS: return process::groups(static_cast<std::int32_t>(a), to<std::uint32_t>(b));
	case calls::GETUID:
	case calls::GETEUID: return static_cast<std::int32_t>(getuid());
	case calls::GETGID:
	case calls::GETEGID: return static_cast<std::int32_t>(getgid());
#else
	case calls::GETGROUPS32: return process::groups(static_cast<std::int32_t>(a), to<std::uint32_t>(b));
	case calls::GETUID32:
	case calls::GETEUID32: return static_cast<std::int32_t>(getuid());
	case calls::GETGID32:
	case calls::GETEGID32: return static_cast<std::int32_t>(getgid());
	case calls::CLOCK_GETTIME64: return process::clock_time(a, *to<process::Time64>(b));
	case calls::CLOCK_GETRES_TIME64: return process::clock_resolution(a, to<process::Time64>(b));
	case calls::CLOCK_NANOSLEEP64: return process::sleep(a, b, *to<const process::Time64>(c));
	case calls::PSELECT6_TIME64:
		return linux_layer::waiting::select(static_cast<std::int32_t>(a), to<calls::Descriptors>(b), to<calls::Descriptors>(c),
			to<calls::Descriptors>(d), to<const process::Time64>(e));
#endif
	case calls::CLOCK_GETTIME: return process::clock_time(a, *to<process::Time>(b));
	case calls::CLOCK_GETRES: return process::clock_resolution(a, to<process::Time>(b));
	case calls::CAPGET: return process::capabilities(to<const std::uint32_t>(a), to<std::uint32_t>(b));
	// not there, and known to be asked for: Linux's answer without one, without a message each time
	case calls::IO_URING_SETUP: return -ENOSYS;	// libuv: then epoll
	case calls::INOTIFY_INIT1: return -ENOSYS;	// no file watching (Node's fs.watch)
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
	case calls::GETCPU: return process::processor(to<std::uint32_t>(a), to<std::uint32_t>(b));
	case calls::SCHED_YIELD: return process::give_way();
	case calls::SCHED_GETSCHEDULER: return process::scheduling_policy(static_cast<std::int32_t>(a));
	case calls::SCHED_GETPARAM: return process::scheduling_priority(static_cast<std::int32_t>(a), to<std::int32_t>(b));
	case calls::SCHED_SETSCHEDULER:
		return process::set_scheduling(static_cast<std::int32_t>(a), static_cast<std::int32_t>(b), to<const std::int32_t>(c));
	case calls::SCHED_SETPARAM: return process::set_scheduling(static_cast<std::int32_t>(a), -1, to<const std::int32_t>(b));
	case calls::SCHED_GET_PRIORITY_MAX: return process::priority_limit(static_cast<std::int32_t>(a), true);
	case calls::SCHED_GET_PRIORITY_MIN: return process::priority_limit(static_cast<std::int32_t>(a), false);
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
	case calls::TIMES: return process::times(to<process::Times>(a));
	case calls::GETTIMEOFDAY: return process::time_of_day(to<process::Time>(a));
	case calls::RT_SIGACTION: return process::signal_action(a, to<const process::SignalAction>(b), to<process::SignalAction>(c));
	case calls::RT_SIGSUSPEND: return children::wait_for_signal();
	case calls::RT_SIGPROCMASK: return linux_layer::threads::signal_mask(a, to<const std::uint64_t>(b), to<std::uint64_t>(c), d);
	case calls::SIGALTSTACK: return process::alternate_stack(to<const process::SignalStack>(a), to<process::SignalStack>(b));
	case calls::UNAME: return process::system_name(*to<process::SystemName>(a));
	case calls::PRCTL: return process::control(a);
	case calls::GETRANDOM: return process::random(to<void>(a), b);
#if defined(__x86_64__)
	case calls::GETRLIMIT: return process::limit(a, *to<process::Limit>(b));
#else
	case calls::UGETRLIMIT: return process::limit(a, *to<process::Limit>(b));
#endif
	case calls::PRLIMIT64: return process::limit(static_cast<std::int32_t>(a), b, to<const process::Limit64>(c), to<process::Limit64>(d));
	case calls::SET_ROBUST_LIST: return 0;	// for the locks of a thread that dies: not kept
	case calls::RSEQ: return -linux_layer::translation::linux_error(ENOSYS);	// C libraries do without
	default: return calls::not_there(number);
	}
}

} // namespace linux_layer::system_calls::detail

extern "C" [[gnu::used]] std::intptr_t linux_system_call(const linux_layer::system_calls::Registers &registers)
{
	linux_layer::memory::enter_own();
	const auto started = linux_layer::threads::before_call();	// a turn for the others on a shared core
	linux_layer::threads::lock();
	{
		const auto [number, a, b, c, d, e, f, flags] = registers;
		linux_layer::threads::note_call(number);
	}
	auto &thread = linux_layer::threads::current();
	const auto *const outer_call = thread.call;	// a handler's call inside another
	thread.is_in_call = true;
	thread.call = &registers;
	linux_layer::tracing::before(registers);
	const auto result = linux_layer::system_calls::detail::carry_out(registers);
	linux_layer::tracing::after(registers, result);
	linux_layer::threads::deliver_pending();
	linux_layer::threads::current().call = outer_call;
	linux_layer::threads::after_call(started);
	linux_layer::threads::go_on_in_program();
	return result;
}
