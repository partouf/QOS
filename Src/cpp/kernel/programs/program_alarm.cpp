// Interrupting a program at a time it asked for (see qos/kernel/program_alarm.h)
#include "qos/kernel/program_alarm.h"
#include "qos/abi/syscall.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/clock.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/paging.h"
#include "qos/memory.h"

#include <cstdint>

namespace qos::program_alarm::detail {

constexpr std::int64_t LONGEST = 1000000000;	// nanoseconds of the timer at a time: then it looks again
constexpr std::uint32_t NANOSECONDS_PER_MICROSECOND = 1000;

void start_timer(cpu::Cpu &self, const std::int64_t left)
{
	const auto nanoseconds = static_cast<std::uint32_t>(left <= 0 ? 0 : left < LONGEST ? left : LONGEST);
	apic::interrupt_after(apic::ALARM_VECTOR, nanoseconds / NANOSECONDS_PER_MICROSECOND);
	self.is_alarm_running = true;
}

} // namespace qos::program_alarm::detail

namespace qos::program_alarm {

QOS_CALL bool set(const Alarm &alarm)
{
	// the entry checked too: IRET to an address that can't be one faults in the kernel
	if (alarm.at != 0 && (alarm.at < 0 || !paging::user_readable(alarm.entry, 1)
		|| !paging::user_writable(alarm.interrupted, sizeof(syscall::Interrupted)))) {
		return false;
	}
	swap(alarm);
	return true;
}

QOS_CALL Alarm swap(const Alarm &alarm)
{
	auto &self = cpu::here();
	const auto before = self.alarm;
	self.alarm = alarm;
	self.is_alarm_running = false;	// it may run on for the one before: handle_interrupt looks at the time
	return before;
}

QOS_CALL void go_on()
{
	auto &self = cpu::here();
	if (self.alarm.at != 0 && !self.is_alarm_running) {
		detail::start_timer(self, self.alarm.at - clock::monotonic());
	}
}

QOS_CALL void handle_interrupt(irq::Interrupted &interrupted)
{
	constexpr std::uintptr_t RING_MASK = 3;
	constexpr std::uintptr_t CLEARED_FLAGS = 0x100 | 0x400 | 0x4000 | 0x40000;	// TF, DF, NT, AC
	auto &self = cpu::here();
	self.is_alarm_running = false;
	if ((interrupted.cs & RING_MASK) != RING_MASK || self.alarm.at == 0) {
		return;
	}
	const auto left = self.alarm.at - clock::monotonic();
	if (left > 0) {
		detail::start_timer(self, left);
		return;
	}
	const auto alarm = swap(NONE);
	const syscall::Interrupted kept{interrupted.instruction, interrupted.stack, interrupted.flags};
	if (!paging::user_writable(alarm.interrupted, sizeof(kept))) {
		return;	// unmapped meanwhile
	}
	memcpy(reinterpret_cast<void *>(alarm.interrupted), &kept, sizeof(kept));
	interrupted.instruction = alarm.entry;
	interrupted.flags &= ~CLEARED_FLAGS;
}

} // namespace qos::program_alarm
