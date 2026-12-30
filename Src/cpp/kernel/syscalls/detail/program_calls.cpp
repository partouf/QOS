// The calls about programs: ending, numbers, limits, starting, copying, their status (see calls.h)
#include "calls.h"

#include "qos/abi/arguments.h"
#include "qos/abi/limits.h"
#include "qos/abi/run.h"
#include "qos/abi/syscall.h"
#include "qos/modules/channels.h"
#include "qos/modules/threads.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/programs.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/threads.h"
#include "qos/kernel/usermode.h"
#include "qos/memory.h"

#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

namespace qos::syscall::detail {

std::uint32_t exit(const std::uint32_t code)
{
	if (!qos::usermode::running()) {
		return qos::syscall::ERROR;	// called by the kernel itself
	}
	if (qos::threads::current_id() != ::threads::MAIN) {
		qos::programs::end_from_thread(code);
	}
	qos::usermode::exit(code);		// back into usermode::run(), doesn't return
}

std::uint32_t exit_thread(const std::uint32_t exit_value)
{
	if (!qos::usermode::running()) {
		return qos::syscall::ERROR;
	}
	qos::usermode::exit(exit_value);
}

// getpid: the calling program's number
std::uint32_t program_call()
{
	const auto *program = qos::program::current();
	return program != nullptr ? program->number : qos::syscall::ERROR;
}

// prlimit: the request is read from the caller, old_limit written back
std::uint32_t limits_call(const std::uintptr_t pointer)
{
	qos::limits::Request request;
	if (!qos::paging::user_writable(pointer, sizeof(request))) {
		return qos::limits::BAD_REQUEST;
	}
	memcpy(&request, reinterpret_cast<const void *>(pointer), sizeof(request));
	const auto *caller = qos::program::current();
	const auto caller_number = caller != nullptr ? caller->number : ::programs::NONE;
	const auto target = request.program == 0 ? caller_number : request.program;
	auto *program = qos::programs::running(target);
	// reading is open to every program; changing only a program's own, of
	// those it started, or as a daemon of its clearance or a less privileged one
	if (request.has_new_limit != 0 && program != nullptr && !qos::programs::may_act_on(caller_number, target)) {
		return qos::limits::NOT_ALLOWED;
	}
	const auto result = qos::program::limit(program, static_cast<qos::limits::Resource>(request.resource),
		request.has_new_limit != 0 ? &request.new_limit : nullptr, request.old_limit);
	if (result == qos::limits::OK) {
		memcpy(reinterpret_cast<void *>(pointer), &request, sizeof(request));
	}
	return result;
}

// RUN's texts, copied out of the caller before anything is loaded (the
// loader switches to the new program's space, where the caller's pointers
// mean nothing). Carried out on the boot processor only, one call at a
// time: one set is enough. The arguments have the room the new program's
// stack has for them; the path and the files come onto the heap, as long
// as they are (HeapText).
struct RunTexts {
	char arguments[qos::run::MAX_ARGUMENTS];
	std::string_view argument_views[qos::arguments::MAX_COUNT];
};
constinit RunTexts run_texts = {};

// Bytes on the kernel heap for a call, given back at its end
class HeapText {
public:
	HeapText() = default;
	~HeapText() { qos::heap::free(bytes_); }
	HeapText(const HeapText &) = delete;
	HeapText &operator=(const HeapText &) = delete;

	// room for size bytes; false if the heap has none
	bool make(const std::uint32_t size)
	{
		bytes_ = static_cast<char *>(qos::heap::allocate(size));
		size_ = size;
		return bytes_ != nullptr;
	}
	std::span<char> span() const { return {bytes_, size_}; }

private:
	char *bytes_ = nullptr;
	std::uint32_t size_ = 0;
};

// length bytes at pointer from the caller into into; false if they aren't
// its memory or don't fit
bool copy_from_caller(const char *pointer, const std::uint32_t length, std::span<char> into, std::string_view &copied);

// The same onto the heap, as long as it is; false if it isn't the caller's
// memory or the heap has no room
bool copy_from_caller(const char *pointer, const std::uint32_t length, HeapText &into, std::string_view &copied)
{
	return (length == 0 || qos::paging::user_readable(reinterpret_cast<std::uintptr_t>(pointer), length)) && into.make(length)
		&& copy_from_caller(pointer, length, into.span(), copied);
}

bool copy_from_caller(const char *pointer, const std::uint32_t length, std::span<char> into, std::string_view &copied)
{
	if (length > into.size() || (length != 0 && !qos::paging::user_readable(reinterpret_cast<std::uintptr_t>(pointer), length))) {
		return false;
	}
	memcpy(into.data(), pointer, length);
	copied = std::string_view{into.data(), length};
	return true;
}

// The arguments as views: each ends with a '\0'; nothing if one doesn't or
// there are too many
std::span<const std::string_view> unpack_arguments(const std::string_view packed)
{
	std::uint32_t count = 0;
	std::uint32_t start = 0;
	for (std::uint32_t i = 0; i < packed.size(); ++i) {
		if (packed[i] != '\0') {
			continue;
		}
		if (count == qos::arguments::MAX_COUNT) {
			return {};
		}
		run_texts.argument_views[count++] = packed.substr(start, i - start);
		start = i + 1;
	}
	if (start != packed.size()) {
		return {};
	}
	return std::span<const std::string_view>{run_texts.argument_views, count};
}

// The daemons to any (sbin/sudod to one of sshd's), every program to the
// remote ones it made
bool may_lead_to_terminal(const qos::program::Program &caller, const std::uint32_t terminal)
{
	if (terminal < channels::TERMINALS + channels::REMOTE_TERMINALS && caller.clearance <= ::programs::CLEARANCE_DAEMONS) {
		return true;
	}
	const auto owns_remote = qos::symbols::find_export<channels::owns_remote>();
	return owns_remote != nullptr && owns_remote(caller.number, static_cast<channels::Terminal>(terminal));
}

// The user a request with AS_USER gives, whose Request is copied already;
// STARTED if it is in user (for users::release)
qos::run::Result copy_user(const qos::program::Program &caller, const std::uintptr_t request_pointer, qos::users::User &user)
{
	using qos::run::Result;
	qos::run::UserRequest request;
	if (caller.clearance > ::programs::CLEARANCE_DAEMONS || !qos::paging::user_readable(request_pointer, sizeof(request))) {
		return Result::INVALID;
	}
	memcpy(&request, reinterpret_cast<const void *>(request_pointer), sizeof(request));
	const auto groups = reinterpret_cast<std::uintptr_t>(request.groups);
	const auto bytes = std::uint64_t{request.group_count} * sizeof(std::uint32_t);
	if (request.uid == qos::run::NO_ID || request.gid == qos::run::NO_ID || bytes > std::numeric_limits<std::uint32_t>::max()
		|| (bytes != 0 && !qos::paging::user_readable(groups, static_cast<std::uint32_t>(bytes)))) {
		return Result::INVALID;
	}
	if (!qos::users::make(request.uid, request.gid, request.group_count, user)) {
		return Result::NO_MEMORY;
	}
	if (bytes != 0) {
		memcpy(qos::users::groups_of(user).data(), request.groups, static_cast<std::uint32_t>(bytes));
	}
	return Result::STARTED;
}

// RUN: start a program as the caller asks, with its limits and streams
std::uint32_t run_call(const std::uintptr_t request_pointer, const std::uintptr_t number_pointer)
{
	using qos::run::Result;
	const auto *caller = qos::program::current();
	qos::run::Request request;
	if (caller == nullptr || !qos::paging::user_readable(request_pointer, sizeof(request))
		|| !qos::paging::user_writable(number_pointer, sizeof(std::uint32_t))) {
		return static_cast<std::uint32_t>(Result::INVALID);
	}
	memcpy(&request, reinterpret_cast<const void *>(request_pointer), sizeof(request));
	std::string_view path;
	std::string_view packed_arguments;
	std::string_view streams[3];
	HeapText path_text;
	HeapText stream_texts[3];
	const bool copied = copy_from_caller(request.path, request.path_length, path_text, path)
		&& copy_from_caller(request.arguments, request.arguments_length, run_texts.arguments, packed_arguments)
		&& copy_from_caller(request.in, request.in_length, stream_texts[0], streams[0])
		&& copy_from_caller(request.out, request.out_length, stream_texts[1], streams[1])
		&& copy_from_caller(request.err, request.err_length, stream_texts[2], streams[2]);
	const auto arguments = unpack_arguments(packed_arguments);
	if (copied && arguments.empty() && !packed_arguments.empty() && packed_arguments.back() == '\0') {
		return static_cast<std::uint32_t>(Result::ARGUMENTS_TOO_BIG);	// more than qos::arguments::MAX_COUNT
	}
	if (request.arguments_length > qos::run::MAX_ARGUMENTS) {
		return static_cast<std::uint32_t>(Result::ARGUMENTS_TOO_BIG);
	}
	if (!copied || path.empty() || (arguments.empty() && !packed_arguments.empty())
		|| request.sharing > qos::run::Sharing::ONLY || (request.flags & ~(qos::run::APPEND | qos::run::AS_USER)) != 0
		|| (request.clearance != qos::run::CALLERS_CLEARANCE && (request.clearance < caller->clearance || request.clearance > ::programs::CLEARANCE_LOWEST))
		|| (request.terminal != qos::run::CALLERS_STREAMS
			&& !may_lead_to_terminal(*caller, request.terminal))) {
		return static_cast<std::uint32_t>(Result::INVALID);
	}
	qos::programs::Redirect redirect{streams[0], streams[1], streams[2], (request.flags & qos::run::APPEND) != 0};
	redirect.sharing = static_cast<::programs::Sharing>(request.sharing);
	redirect.parent = caller->number;
	redirect.limits = &caller->limits;	// LIMITS is carried out here too: nothing changes them meanwhile
	redirect.clearance = request.clearance == qos::run::CALLERS_CLEARANCE ? caller->clearance : request.clearance;	// never more privilege
	if (request.terminal != qos::run::CALLERS_STREAMS) {
		redirect.terminal = request.terminal;
	}
	qos::users::User other_user;
	redirect.user = &caller->user;
	if ((request.flags & qos::run::AS_USER) != 0) {
		if (const auto copied_user = copy_user(*caller, request_pointer, other_user); copied_user != Result::STARTED) {
			return static_cast<std::uint32_t>(copied_user);
		}
		redirect.user = &other_user;
	}
	const auto started = qos::programs::start(::programs::IfNoFreeCore::DONT_RUN, path, arguments, redirect);
	qos::users::release(other_user);
	if (started.result == Result::STARTED) {
		memcpy(reinterpret_cast<void *>(number_pointer), &started.number, sizeof(started.number));
	}
	return static_cast<std::uint32_t>(started.result);
}

// COPY_PROGRAM's arguments, and the caller's GS and its base, which only
// its own core has
struct CopyRequest {
	std::uintptr_t entry;
	std::uintptr_t stack;
	std::uint32_t sharing;
	qos::usermode::ThreadData thread_data;
};

// On the boot processor, as the caller
QOS_CALL std::uint32_t copy_on_boot_processor(void *argument)
{
	const auto &request = *static_cast<const CopyRequest *>(argument);
	const auto *caller = qos::program::current();
	if (caller == nullptr || request.sharing > static_cast<std::uint32_t>(qos::run::Sharing::ONLY)
		|| !qos::paging::user_readable(request.entry, 1)) {
		return qos::run::NO_COPY + static_cast<std::uint32_t>(qos::run::Result::INVALID);
	}
	const auto started = qos::programs::start_copy(*caller, request.entry, request.stack, request.thread_data,
		static_cast<::programs::Sharing>(request.sharing));
	return started.result == qos::run::Result::STARTED ? started.number
		: qos::run::NO_COPY + static_cast<std::uint32_t>(started.result);
}

// On the caller's core (stays_on_caller): the copy starts with its GS and base
std::uint32_t copy_call(const std::uintptr_t entry, const std::uintptr_t stack, const std::uint32_t sharing)
{
	CopyRequest request{entry, stack, sharing, qos::usermode::thread_data()};
	return qos::forwarded_calls::call(copy_on_boot_processor, &request);
}

// STATUS: a program's state, and its exit code once it ended
std::uint32_t status_call(const std::uint32_t number, const std::uintptr_t exit_code_pointer)
{
	if (!qos::paging::user_writable(exit_code_pointer, sizeof(std::uint32_t))) {
		return qos::syscall::ERROR;
	}
	std::uint32_t exit_code = 0;
	const auto status = qos::programs::status(number, exit_code);
	if (status == qos::run::Status::ENDED) {
		memcpy(reinterpret_cast<void *>(exit_code_pointer), &exit_code, sizeof(exit_code));
	}
	return static_cast<std::uint32_t>(status);
}

} // namespace qos::syscall::detail
