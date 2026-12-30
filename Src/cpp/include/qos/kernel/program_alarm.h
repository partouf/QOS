#pragma once
// Interrupting a program at a time it asked for (the system call
// INTERRUPT_AT, qos/abi/syscall.h): ring 3 goes on in an entry of the
// program's own, on the same core. It gives the core to nobody else: QOS
// stays cooperative.
//
// The core's local APIC timer, one-shot, brings it. apic::nap uses the same
// timer, so whatever rests in the kernel may stop it: go_on(), before every
// return to ring 3, starts it again. An interrupt that finds the kernel
// changes nothing; the program is interrupted once it is back in ring 3.
#include "qos/kernel/irq.h"
#include "qos/qos.h"

#include <cstdint>

namespace qos::program_alarm {

// One per thread; a shared core's tasks each keep theirs (qos::tasks)
struct Alarm {
	std::int64_t at;	// clock::monotonic; 0: none
	std::uintptr_t entry;
	std::uintptr_t interrupted;	// the program's syscall::Interrupted
};
constexpr Alarm NONE{};

// The running thread's from now on, in place of the one before; false for
// addresses that aren't the program's
QOS_CALL bool set(const Alarm &alarm);

// Another thread's on this core; the one before. For qos::tasks and usermode::run.
QOS_CALL Alarm swap(const Alarm &alarm);

// Before a return to ring 3, interrupts off
QOS_CALL void go_on();

// On apic::ALARM_VECTOR
QOS_CALL void handle_interrupt(irq::Interrupted &interrupted);

} // namespace qos::program_alarm
