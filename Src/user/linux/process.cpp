// The Linux system calls about the program and the machine (process.h)
#include "process.h"
#include "children.h"
#include "memory.h"
#include "threads.h"
#include "translation.h"

#include <algorithm>
#include <alloca.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iterator>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "qos/modules/memory.h"
#include "qos/runtime/floating_point.h"
#include "qos/runtime/programs.h"

namespace linux_layer::process::detail {

constexpr std::uint32_t MOST_ENTROPY = 256;	// getentropy's at a time
constexpr std::uint32_t SIGNALS = 64;
constexpr std::uint32_t DEFAULT = 0;	// SIG_DFL
constexpr std::uint32_t IGNORE = 1;	// SIG_IGN
SignalAction actions[SIGNALS];	// [signal - 1]
#if defined(__x86_64__)
using Handler = void(int signal, void *information, void *context);
#else
using Handler = void [[gnu::cdecl, gnu::regparm(0)]] (int signal, void *information, void *context);
#endif

#if defined(__x86_64__)
// handler(signal, information, context) called with RSP at top (16-aligned
// here), back on this stack afterwards. Its own system calls go on this
// stack below what is in use of it now: *entry_top.
using HandlerFunction = Handler *;
extern "C" void linux_call_on_stack(HandlerFunction handler, std::uint64_t signal, void *information, void *context,
	std::uintptr_t top, std::uintptr_t *entry_top);
asm(R"(
	.globl linux_call_on_stack
	.type linux_call_on_stack, @function
linux_call_on_stack:
	push rbp
	mov rbp, rsp
	mov rax, rsp
	and rax, -16
	mov [r9], rax
	mov rsp, r8
	and rsp, -16
	mov rax, rdi
	mov rdi, rsi
	mov rsi, rdx
	mov rdx, rcx
	call rax
	mov rsp, rbp
	pop rbp
	ret
)");
#endif

// The program's RSP in the calling thread's system call (0: in none)
std::uintptr_t program_stack()
{
	const auto *const call = threads::current().call;
	if (call == nullptr) {
		return 0;
	}
	const auto &frame = children::frame_of(*call);
#if defined(__x86_64__)
	return *(&frame.back_to + 1);	// the entry keeps it behind the address to go back to
#else
	return reinterpret_cast<std::uintptr_t>(&frame.back_to + 1);	// the program's stack goes on there
#endif
}

bool is_within(const SignalStack &stack, const std::uintptr_t address)
{
	return address >= stack.base && address - stack.base < stack.size;
}

constexpr std::uintptr_t NO_LIMIT = ~std::uintptr_t{0};	// Linux's RLIM_INFINITY
constexpr std::uint64_t NO_LIMIT_64 = ~std::uint64_t{0};

template <typename Time>
std::int32_t clock_time(const std::uint32_t linux_clock, Time &into)
{
	clockid_t clock;
	if (!translation::clock(linux_clock, clock)) {
		return -EINVAL;
	}
	timespec now;
	if (clock_gettime(clock, &now) != 0) {
		return -translation::linux_error(errno);
	}
	into.seconds = now.tv_sec;
	into.nanoseconds = now.tv_nsec;
	return 0;
}

template <typename Time>
std::int32_t clock_resolution(const std::uint32_t linux_clock, Time *into)
{
	clockid_t clock;
	if (!translation::clock(linux_clock, clock)) {
		return -EINVAL;
	}
	if (into != nullptr) {
		into->seconds = 0;
		into->nanoseconds = 1;
	}
	return 0;
}

template <typename Time>
std::int32_t sleep(const std::uint32_t linux_clock, const std::uint32_t flags, const Time &wanted)
{
	constexpr std::uint32_t ABSOLUTE = 1;	// TIMER_ABSTIME
	constexpr std::int64_t SECOND = 1000000000;
	clockid_t clock;
	if (!translation::clock(linux_clock, clock) || wanted.nanoseconds < 0 || wanted.nanoseconds >= SECOND || wanted.seconds < 0) {
		return -EINVAL;
	}
	auto left = wanted.seconds * SECOND + wanted.nanoseconds;
	if ((flags & ABSOLUTE) != 0) {
		timespec now;
		clock_gettime(clock, &now);
		left -= now.tv_sec * SECOND + now.tv_nsec;
	}
	if (left <= 0) {
		return 0;
	}
	const timespec time{.tv_sec = static_cast<time_t>(left / SECOND), .tv_nsec = static_cast<long>(left % SECOND)};
	return translation::result_of(nanosleep(&time, nullptr));
}

std::uintptr_t limit_of(const rlim_t limit)
{
	return limit >= NO_LIMIT || limit == RLIM_INFINITY ? NO_LIMIT : static_cast<std::uintptr_t>(limit);
}

std::uint64_t limit_64_of(const rlim_t limit)
{
	return limit == RLIM_INFINITY ? NO_LIMIT_64 : static_cast<std::uint64_t>(limit);
}

// Linux's number for a resource; -1 for one QOS hasn't
int resource_of(const std::uint32_t linux_resource)
{
	constexpr int RESOURCES[] = {RLIMIT_CPU, RLIMIT_FSIZE, RLIMIT_DATA, RLIMIT_STACK, RLIMIT_CORE, -1, RLIMIT_NPROC, RLIMIT_NOFILE, -1, RLIMIT_AS};
	return linux_resource < std::size(RESOURCES) ? RESOURCES[linux_resource] : -1;
}

constexpr std::int32_t OTHER = 0, FIFO = 1, ROUND_ROBIN = 2, BATCH = 3, IDLE = 5;	// SCHED_*

bool is_own(const std::int32_t id)
{
	return id == 0 || id == getpid() || threads::with_id(id) != nullptr;
}

bool is_real_time(const std::int32_t policy)
{
	return policy == FIFO || policy == ROUND_ROBIN;
}

} // namespace linux_layer::process::detail

namespace linux_layer::process {

std::int32_t clock_time(const std::uint32_t clock, Time32 &into) { return detail::clock_time(clock, into); }
std::int32_t clock_time(const std::uint32_t clock, Time64 &into) { return detail::clock_time(clock, into); }
std::int32_t clock_resolution(const std::uint32_t clock, Time32 *into) { return detail::clock_resolution(clock, into); }
std::int32_t clock_resolution(const std::uint32_t clock, Time64 *into) { return detail::clock_resolution(clock, into); }

std::int32_t groups(const std::int32_t size, std::uint32_t *into)
{
	static_assert(sizeof(gid_t) == sizeof(*into));
	const auto count = getgroups(size, reinterpret_cast<gid_t *>(into));
	return count < 0 ? -translation::linux_error(errno) : count;
}

std::int32_t capabilities(const std::uint32_t *header, std::uint32_t *data)
{
	constexpr std::uint32_t VERSION_1 = 0x19980330;	// _LINUX_CAPABILITY_VERSION_1: one set of three words
	if (header == nullptr) {
		return -EFAULT;
	}
	if (data != nullptr) {
		std::memset(data, 0, (header[0] == VERSION_1 ? 3 : 6) * sizeof(std::uint32_t));
	}
	return 0;
}

std::int32_t sleep(const std::uint32_t clock, const std::uint32_t flags, const Time32 &wanted)
{
	return detail::sleep(clock, flags, Time64{wanted.seconds, wanted.nanoseconds});
}
std::int32_t sleep(const std::uint32_t clock, const std::uint32_t flags, const Time64 &wanted)
{
	return detail::sleep(clock, flags, wanted);
}

std::int32_t time_of_day(Time *into)
{
	constexpr std::uint32_t REALTIME = 0;
	if (into == nullptr) {
		return 0;
	}
	const auto result = detail::clock_time(REALTIME, *into);
	into->nanoseconds /= 1000;
	return result;
}

std::intptr_t seconds(std::intptr_t *const into)
{
	const auto now = static_cast<std::intptr_t>(std::time(nullptr));
	if (into != nullptr) {
		*into = now;
	}
	return now;
}

std::int32_t usage(const std::int32_t whose, Usage *const into)
{
	struct rusage own;
	if (getrusage(whose, &own) != 0) {
		return -translation::linux_error(errno);
	}
	static_assert(sizeof(Usage) == 18 * sizeof(std::intptr_t));
	*into = Usage{};
	into->seconds = static_cast<std::intptr_t>(own.ru_utime.tv_sec);
	into->microseconds = static_cast<std::intptr_t>(own.ru_utime.tv_usec);
	return 0;
}

std::intptr_t times(Times *const into)
{
	constexpr std::intptr_t TICKS = 100;	// a second (AT_CLKTCK)
	if (into != nullptr) {
		Usage used;
		if (const auto result = usage(RUSAGE_SELF, &used); result != 0) {
			return result;
		}
		*into = Times{.user = used.seconds * TICKS + used.microseconds / (1000000 / TICKS), .system = 0, .children_user = 0,
			.children_system = 0};
	}
	timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return static_cast<std::intptr_t>(now.tv_sec) * TICKS + now.tv_nsec / (1000000000 / TICKS);
}

std::int32_t signal_action(const std::uint32_t signal, const SignalAction *const action, SignalAction *const before)
{
	constexpr std::uint32_t KILL = 9;
	constexpr std::uint32_t STOP = 19;
	if (signal == 0 || signal > detail::SIGNALS || (action != nullptr && (signal == KILL || signal == STOP))) {
		return -EINVAL;
	}
	auto &own = detail::actions[signal - 1];
	const auto was = own;	// action and before may be the same place
	if (action != nullptr) {
		own = *action;
	}
	if (before != nullptr) {
		*before = was;
	}
	return 0;
}

std::int32_t alternate_stack(const SignalStack *const now, SignalStack *const before)
{
	constexpr std::int32_t ON_IT = 1;	// SS_ONSTACK
	constexpr std::int32_t DISABLED = 2;	// SS_DISABLE
	constexpr std::uintptr_t SMALLEST = 2048;	// MINSIGSTKSZ
	auto &thread = threads::current();
	const auto was = thread.alternate;
	const bool is_on_it = (was.flags & DISABLED) == 0 && detail::is_within(was, detail::program_stack());
	if (now != nullptr) {
		const auto wanted = *now;
		if (is_on_it) {
			return -EPERM;
		}
		if ((wanted.flags & ~(DISABLED | ON_IT)) != 0) {
			return -EINVAL;
		}
		if ((wanted.flags & DISABLED) != 0) {
			thread.alternate = SignalStack{.base = 0, .flags = DISABLED, .size = 0};
		} else if (wanted.size < SMALLEST) {
			return -ENOMEM;
		} else {
			thread.alternate = SignalStack{.base = wanted.base, .flags = 0, .size = wanted.size};
		}
	}
	if (before != nullptr) {
		*before = was;
		before->flags = (was.flags & DISABLED) != 0 ? DISABLED : is_on_it ? ON_IT : 0;
	}
	return 0;
}

bool is_ignored(const std::uint32_t signal)
{
	return signal >= 1 && signal <= detail::SIGNALS && detail::actions[signal - 1].handler == detail::IGNORE;
}

bool has_handler(const std::uint32_t signal)
{
	return signal >= 1 && signal <= detail::SIGNALS && detail::actions[signal - 1].handler > detail::IGNORE;
}

Delivered deliver(const std::uint32_t signal)
{
	constexpr std::uint32_t ONCE = 0x80000000;	// SA_RESETHAND
	auto &action = detail::actions[signal - 1];
	const auto handler = action.handler;
	if (handler <= detail::IGNORE) {
		return handler == detail::IGNORE ? Delivered::IS_IGNORED : Delivered::BY_DEFAULT;
	}
	if ((action.flags & ONCE) != 0) {
		action.handler = detail::DEFAULT;
	}
	// Linux's siginfo_t and ucontext_t, for a handler with SA_SIGINFO: only
	// the signal's number is in them
	alignas(16) std::uint32_t information[32] = {signal};
	alignas(16) std::uint32_t context[256] = {};
	// while it runs, its own signal (unless SA_NODEFER) and its sa_mask are
	// blocked in the thread, as on Linux: no handler runs inside itself
	constexpr std::uint32_t NOT_DEFERRED = 0x40000000;	// SA_NODEFER
	auto &thread = threads::current();
	const auto blocked_before = thread.blocked;
	std::uint64_t mask = 0;
	std::memcpy(&mask, action.mask, sizeof(mask));
	thread.blocked |= mask | ((action.flags & NOT_DEFERRED) != 0 ? 0 : threads::bit_of(signal));
	// the handler is the program's code, and makes system calls of its own:
	// the lock around them (threads.h) is let go meanwhile
#if defined(__x86_64__)
	// on its signal stack (SA_ONSTACK) unless it is on it already, else on
	// the program's below its red zone; the handler's own system calls on
	// the entry stack below this frame
	constexpr std::uintptr_t ON_STACK = 0x08000000;	// SA_ONSTACK
	constexpr std::uintptr_t RED_ZONE = 128;
	const auto program_at = detail::program_stack();
	const auto &alternate = thread.alternate;
	const bool is_alternate = (action.flags & ON_STACK) != 0 && (alternate.flags & 2) == 0
		&& !detail::is_within(alternate, program_at);
	const auto top = is_alternate ? alternate.base + alternate.size : program_at - RED_ZONE;
	auto &entry_stack = thread.entry_stack;
	const auto entry_top = entry_stack.top;
	// the handler may change every register, the system call it comes in
	// keeps them (its entry only the lower halves of AVX's)
	auto *const registers = alloca(qos::runtime::floating_point::room());
	qos::runtime::floating_point::save(registers);
	threads::go_on_in_program();
	if (program_at != 0) {
		detail::linux_call_on_stack(reinterpret_cast<detail::Handler *>(handler), signal, information, context, top, &entry_stack.top);
	} else {
		reinterpret_cast<detail::Handler *>(handler)(static_cast<int>(signal), information, context);
	}
	qos::runtime::floating_point::restore(registers);
	thread.is_in_call = true;
	memory::enter_own();
	threads::lock();
	entry_stack.top = entry_top;
#else
	threads::unlock();
	memory::leave_to_program();
	reinterpret_cast<detail::Handler *>(handler)(static_cast<int>(signal), information, context);
	memory::enter_own();
	threads::lock();
#endif
	threads::current().blocked = blocked_before;
	return Delivered::IS_HANDLED;
}

void forget_handlers()
{
	for (auto &action : detail::actions) {
		action = {.handler = action.handler == detail::IGNORE ? detail::IGNORE : detail::DEFAULT, .flags = 0, .restorer = 0, .mask = {}};
	}
}

std::int32_t system_name(SystemName &into)
{
	utsname own;
	if (uname(&own) != 0) {
		return -translation::linux_error(errno);
	}
	// Linux's name and a version of it: programs look whether theirs is new
	// enough. That it is QOS stands in the version.
	into = SystemName{.system = "Linux", .node = {}, .release = "6.1.0-qos", .version = {}, .machine = {}, .domain = "(none)"};
	std::snprintf(into.machine, sizeof(into.machine), "%s", own.machine);	// QOS's: the program's width
	std::snprintf(into.node, sizeof(into.node), "%s", own.nodename);
	std::snprintf(into.version, sizeof(into.version), "bin/linux on %s %s", own.sysname, own.release);
	return 0;
}

std::int32_t control(const std::uint32_t option)
{
	constexpr std::uint32_t SET_NAME = 15;
	return option == SET_NAME ? 0 : -EINVAL;
}

std::int32_t random(void *into, const std::uint32_t length)
{
	for (std::uint32_t done = 0; done < length;) {
		const auto part = std::min(length - done, detail::MOST_ENTROPY);
		if (getentropy(static_cast<char *>(into) + done, part) != 0) {
			return -translation::linux_error(errno);
		}
		done += part;
	}
	return static_cast<std::int32_t>(length);
}

std::int32_t system_info(SystemInfo &into)
{
	static_assert(sizeof(SystemInfo) == (sizeof(std::uintptr_t) == 8 ? 112 : 64));
	constexpr std::uint32_t FRAME = 4096;
	timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	into = SystemInfo{};
	into.uptime = static_cast<std::intptr_t>(now.tv_sec);
	into.total_memory = std::uintptr_t{::memory::usable_frames()} * FRAME;
	into.free_memory = std::uintptr_t{::memory::free_frames()} * FRAME;
	into.processes = 1;
	into.memory_unit = 1;
	return 0;
}

std::int32_t give_way()
{
	const threads::Unlocked unlocked;
	qos::runtime::rest(0);
	return 0;
}

std::int32_t scheduling_policy(const std::int32_t id)
{
	return detail::is_own(id) ? detail::OTHER : -ESRCH;
}

std::int32_t scheduling_priority(const std::int32_t id, std::int32_t *const priority)
{
	if (!detail::is_own(id)) {
		return -ESRCH;
	}
	*priority = 0;
	return 0;
}

std::int32_t set_scheduling(const std::int32_t id, const std::int32_t policy, const std::int32_t *const priority)
{
	if (!detail::is_own(id)) {
		return -ESRCH;
	}
	const bool is_ordinary = policy == -1 || policy == detail::OTHER || policy == detail::BATCH || policy == detail::IDLE;
	if (!is_ordinary) {
		return detail::is_real_time(policy) ? -EPERM : -EINVAL;
	}
	return *priority == 0 ? 0 : -EINVAL;
}

std::int32_t priority_limit(const std::int32_t policy, const bool is_most)
{
	if (detail::is_real_time(policy)) {
		return is_most ? 99 : 1;
	}
	return policy == detail::OTHER || policy == detail::BATCH || policy == detail::IDLE ? 0 : -EINVAL;
}

std::int32_t affinity(const std::uintptr_t size, void *const mask)
{
	if (size < sizeof(std::uintptr_t) || size % sizeof(std::uintptr_t) != 0) {
		return -EINVAL;
	}
	const std::uintptr_t first = 1;
	std::memcpy(mask, &first, sizeof(first));
	return static_cast<std::int32_t>(sizeof(first));
}

std::int32_t processor(std::uint32_t *const cpu, std::uint32_t *const node)
{
	if (cpu != nullptr) {
		*cpu = 0;
	}
	if (node != nullptr) {
		*node = 0;
	}
	return 0;
}

std::int32_t limit(const std::uint32_t resource, Limit &into)
{
	const int own = detail::resource_of(resource);
	rlimit limit;
	if (own == -1 || getrlimit(own, &limit) != 0) {
		return -EINVAL;
	}
	into = Limit{detail::limit_of(limit.rlim_cur), detail::limit_of(limit.rlim_max)};
	return 0;
}

std::int32_t limit(const std::int32_t program, const std::uint32_t resource, const Limit64 *const wanted, Limit64 *const into)
{
	const int own = detail::resource_of(resource);
	rlimit limit;
	if ((program != 0 && program != getpid()) || own == -1) {
		return program != 0 && program != getpid() ? -translation::linux_error(ESRCH) : -EINVAL;
	}
	if (wanted != nullptr) {
		return -EPERM;
	}
	if (into != nullptr) {
		if (getrlimit(own, &limit) != 0) {
			return -EINVAL;
		}
		*into = Limit64{detail::limit_64_of(limit.rlim_cur), detail::limit_64_of(limit.rlim_max)};
	}
	return 0;
}

} // namespace linux_layer::process
