// The calls about the clocks (see calls.h)
#include "calls.h"

#include "qos/abi/syscall.h"
#include "qos/kernel/clock.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/program_alarm.h"
#include "qos/kernel/programs.h"
#include "qos/memory.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::syscall::detail {

// gettimeofday, clock_gettime: one of the clocks into the caller's int64
std::uint32_t clock_call(const std::uint32_t which, const std::uintptr_t pointer)
{
	if ((which != qos::syscall::UTC_CLOCK && which != qos::syscall::MONOTONIC_CLOCK)
		|| !qos::paging::user_writable(pointer, sizeof(std::int64_t))) {
		return qos::syscall::ERROR;
	}
	const std::int64_t time = which == qos::syscall::UTC_CLOCK ? qos::clock::utc() : qos::clock::monotonic();
	memcpy(reinterpret_cast<void *>(pointer), &time, sizeof(time));
	return 0;
}

// clock_settime, settimeofday: the UTC clock (and the RTC) to the
// caller's int64, for the system's clearances and the daemons only
std::uint32_t set_clock_call(const std::uintptr_t pointer)
{
	const auto *caller = qos::program::current();
	if (caller != nullptr && caller->clearance > ::programs::CLEARANCE_DAEMONS) {
		return qos::syscall::NOT_ALLOWED;
	}
	std::int64_t time;
	if (!qos::paging::user_readable(pointer, sizeof(time))) {
		return qos::syscall::ERROR;
	}
	memcpy(&time, reinterpret_cast<const void *>(pointer), sizeof(time));
	if (time < 0) {
		return qos::syscall::ERROR;
	}
	return qos::clock::set_utc(time) ? 0 : qos::syscall::RTC_NOT_SET;
}

std::uint32_t interrupt_at_call(const std::uintptr_t entry, const std::uintptr_t interrupted, const std::uintptr_t time)
{
	if (sizeof(time) < sizeof(std::int64_t) || qos::program::current() == nullptr) {
		return qos::syscall::ERROR;
	}
	return qos::program_alarm::set({static_cast<std::int64_t>(time), entry, interrupted}) ? 0 : qos::syscall::ERROR;
}

} // namespace qos::syscall::detail
