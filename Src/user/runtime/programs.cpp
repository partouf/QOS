// Starting programs and asking how they are (qos/runtime/programs.h)
#include "qos/runtime/programs.h"

#include "qos/abi/run.h"
#include "qos/abi/syscall.h"
#include "qos/runtime/system_call.h"

#include <cstdint>
#include <cstring>
#include <expected>
#include <initializer_list>
#include <span>
#include <string_view>

namespace qos::runtime {

namespace detail {

// user: nullptr for the caller's
std::expected<std::uint32_t, run::Result> start(const User *user, const std::string_view path,
	const std::span<const std::string_view> arguments, const run::Sharing sharing, const Streams &streams, const std::uint32_t clearance)
{
	char packed[run::MAX_ARGUMENTS];
	std::uint32_t length = 0;
	for (const auto argument : arguments) {
		if (length + argument.size() + 1 > sizeof(packed)) {
			return std::unexpected{run::Result::ARGUMENTS_TOO_BIG};
		}
		std::memcpy(packed + length, argument.data(), argument.size());
		length += argument.size();
		packed[length++] = '\0';
	}
	run::UserRequest request{.request = {
		.path = path.data(), .path_length = static_cast<std::uint32_t>(path.size()),
		.arguments = packed, .arguments_length = length,
		.in = streams.in.data(), .in_length = static_cast<std::uint32_t>(streams.in.size()),
		.out = streams.out.data(), .out_length = static_cast<std::uint32_t>(streams.out.size()),
		.err = streams.err.data(), .err_length = static_cast<std::uint32_t>(streams.err.size()),
		.sharing = sharing, .flags = streams.append ? run::APPEND : 0, .clearance = clearance,
		.terminal = streams.terminal}, .uid = 0, .gid = 0, .groups = nullptr, .group_count = 0};
	if (user != nullptr) {
		request.request.flags |= run::AS_USER;
		request.uid = user->uid;
		request.gid = user->gid;
		request.groups = user->groups.data();
		request.group_count = static_cast<std::uint32_t>(user->groups.size());
	}
	std::uint32_t number = 0;
	const auto result = static_cast<run::Result>(system_call(syscall::RUN, reinterpret_cast<std::uintptr_t>(&request),
		reinterpret_cast<std::uintptr_t>(&number)));
	if (result != run::Result::STARTED) {
		return std::unexpected{result};
	}
	return number;
}

} // namespace detail

std::expected<std::uint32_t, run::Result> run(const std::string_view path, const std::span<const std::string_view> arguments,
	const run::Sharing sharing, const Streams &streams, const std::uint32_t clearance)
{
	return detail::start(nullptr, path, arguments, sharing, streams, clearance);
}

std::expected<std::uint32_t, run::Result> run_as(const User &user, const std::string_view path,
	const std::span<const std::string_view> arguments, const run::Sharing sharing, const Streams &streams, const std::uint32_t clearance)
{
	return detail::start(&user, path, arguments, sharing, streams, clearance);
}

std::expected<std::uint32_t, run::Result> run(const std::string_view path,
	const std::initializer_list<std::string_view> arguments, const run::Sharing sharing, const Streams &streams,
	const std::uint32_t clearance)
{
	return run(path, std::span<const std::string_view>{arguments.begin(), arguments.size()}, sharing, streams, clearance);
}

ProgramStatus status(const std::uint32_t program)
{
	std::uint32_t exit_code = 0;
	const auto status = system_call(syscall::STATUS, program, reinterpret_cast<std::uintptr_t>(&exit_code));
	if (status == syscall::ERROR) {
		return ProgramStatus{run::Status::NO_PROGRAM, 0};
	}
	return ProgramStatus{static_cast<run::Status>(status), exit_code};
}

run::EndResult end(const std::uint32_t program)
{
	return static_cast<run::EndResult>(system_call(syscall::END, program));
}

std::string_view describe(const run::Result result)
{
	switch (result) {
	case run::Result::STARTED: return "started";
	case run::Result::INVALID: return "invalid request";
	case run::Result::NO_FILE: return "no such file";
	case run::Result::NOT_EXECUTABLE: return "not executable";
	case run::Result::NOT_A_PROGRAM: return "not a valid program";
	case run::Result::ARGUMENTS_TOO_BIG: return "arguments too big";
	case run::Result::READ_FAILED: return "can't be read";
	case run::Result::NO_LIBRARY: return "a library is missing";
	case run::Result::UNRESOLVED_IMPORT: return "an import is missing";
	case run::Result::NO_CORE: return "no free processor";
	case run::Result::LIST_FULL: return "too many programs";
	case run::Result::NO_MEMORY: return "no memory";
	case run::Result::STREAMS: return "its streams can't be connected";
	case run::Result::NOT_FOR_QOS: return "not a QOS program";
	case run::Result::OTHER_SYSTEM_CALLS: return "built for another version of QOS";
	case run::Result::LINUX_PROGRAM: return "a Linux program";
	case run::Result::OTHER_PROCESSOR: return "for another processor";
	case run::Result::OVER_LIMIT: return "over the limit of programs";
	}
	return "unknown";
}

void rest(const std::uint32_t microseconds)
{
	system_call(syscall::YIELD, microseconds);
}

} // namespace qos::runtime
