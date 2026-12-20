// System calls carried out on the boot processor (qos/kernel/forwarded_calls.h)
#include "qos/kernel/forwarded_calls.h"

#include "qos/kernel/apic.h"
#include "qos/kernel/clock.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/tasks.h"
#include "qos/kernel/serial_port.h"
#include "qos/kernel/tick_functions.h"
#include "qos/abi/syscall.h"

#include <atomic>
#include <cstdint>

namespace qos::forwarded_calls::detail {

// As many as programs can run at once (QKernel's list), each with one call
// at a time; a caller that finds none free rests and looks again
constexpr std::uint32_t SLOTS = 16;
constexpr std::uint32_t REST_MICROSECONDS = 100;	// the BSP wakes a halted core sooner; one that runs others gives the caller its turn then

enum class SlotState : std::uint32_t {
	FREE,
	FILLING,	// claimed by a caller
	WAITING,	// for the boot processor
	DONE,		// result set, for the caller
};

struct Slot {
	SlotState state;	// only read and written atomically
	std::uintptr_t number;
	std::uintptr_t first, second, third;	// the arguments (syscall::argument)
	std::uintptr_t result;	// a word: GROW_HEAP's address may lie above 4GB
	Work work;		// nullptr: system call number; else work(argument) (call())
	void *argument;
	program::Program *caller;
	std::uint8_t caller_apic_id;	// to wake its core when done
	bool is_caller_resting;	// it stopped looking: wake it (atomically)
};

constinit Slot slots[SLOTS] = {};

// Waking a halted processor takes far longer than most calls do (an
// interrupt through the APIC; in a virtual machine tens of microseconds,
// each way). So both sides go on looking for a while before they halt, and
// the other one sends the interrupt only if this one has stopped looking.
// Each says so first and then looks once more; the other changes the slot
// first and then asks: one of the two always notices (sequentially
// consistent).
constexpr std::int64_t CALLER_LOOKS = 20000;	// ns
constexpr std::int64_t SERVER_LOOKS = 50000;	// ns after its last call: the next one often follows
constinit bool is_server_halting = false;

std::atomic_ref<bool> flag(bool &value)
{
	return std::atomic_ref<bool>{value};
}

std::atomic_ref<SlotState> state_of(Slot &slot)
{
	return std::atomic_ref<SlotState>{slot.state};
}

Slot &claim()
{
	for (;;) {
		for (auto &slot : slots) {
			auto expected = SlotState::FREE;
			if (state_of(slot).compare_exchange_strong(expected, SlotState::FILLING, std::memory_order_acquire)) {
				return slot;
			}
		}
		tasks::rest(REST_MICROSECONDS);
	}
}

bool is_any_waiting()
{
	for (auto &slot : slots) {
		if (state_of(slot).load(std::memory_order_seq_cst) == SlotState::WAITING) {
			return true;
		}
	}
	return false;
}

// One call, as the caller: in its space, as its program
void carry_out(Slot &slot)
{
	const auto previous_space = paging::active_space();
	paging::activate(slot.caller->space);
	auto *const previous = program::act_for(slot.caller);
	slot.result = slot.work != nullptr ? slot.work(slot.argument)
		: syscall::carry_out(slot.number, slot.first, slot.second, slot.third);
	program::act_for(previous);
	paging::activate(previous_space);
	const auto apic_id = slot.caller_apic_id;	// the slot is the caller's again after the store
	state_of(slot).store(SlotState::DONE, std::memory_order_seq_cst);
	if (flag(slot.is_caller_resting).load(std::memory_order_seq_cst)) {	// of the slot's next caller already: one wake too many
		apic::send_ipi(apic_id, apic::WAKE_VECTOR);
	}
}

// The filled slot to the boot processor, as the running program; rest
// until it is done; its result (the slot is free again)
std::uintptr_t hand_over(Slot &slot)
{
	slot.caller = program::caller();
	slot.caller_apic_id = cpu::current()->apic_id;
	flag(slot.is_caller_resting).store(false, std::memory_order_relaxed);
	state_of(slot).store(SlotState::WAITING, std::memory_order_seq_cst);
	if (flag(is_server_halting).load(std::memory_order_seq_cst)) {
		apic::send_ipi(cpu::get(0).apic_id, apic::WAKE_VECTOR);
	}
	const auto start = clock::monotonic();
	while (state_of(slot).load(std::memory_order_acquire) != SlotState::DONE
		&& clock::monotonic() - start < CALLER_LOOKS) {
		asm volatile("pause");
	}
	flag(slot.is_caller_resting).store(true, std::memory_order_seq_cst);
	while (state_of(slot).load(std::memory_order_seq_cst) != SlotState::DONE) {
		tasks::rest(REST_MICROSECONDS);
	}
	const auto result = slot.result;
	state_of(slot).store(SlotState::FREE, std::memory_order_release);
	return result;
}

} // namespace qos::forwarded_calls::detail

namespace qos::forwarded_calls {

QOS_CALL void forward(syscall::Frame &frame)
{
	auto &slot = detail::claim();
	slot.number = syscall::number_or_result(frame);
	slot.first = syscall::argument(frame, 0);
	slot.second = syscall::argument(frame, 1);
	slot.third = syscall::argument(frame, 2);
	slot.work = nullptr;
	slot.argument = nullptr;
	syscall::number_or_result(frame) = detail::hand_over(slot);
}

QOS_CALL std::uint32_t call(const Work work, void *const argument)
{
	const auto *self = cpu::current();
	if (self == nullptr || self->number == 0 || program::current() == nullptr) {
		return work(argument);
	}
	auto &slot = detail::claim();
	slot.work = work;
	slot.argument = argument;
	return static_cast<std::uint32_t>(detail::hand_over(slot));	// work's result
}

QOS_CALL void serve_until(bool (*const is_done)(void *argument), void *const argument)
{
	constexpr std::uint32_t EFLAGS_IF = 1u << 9;
	std::uintptr_t flags;
	asm volatile("pushf; pop %0" : "=r"(flags));
	bool is_output_left = false;
	auto last_call = clock::monotonic() - detail::SERVER_LOOKS;
	for (;;) {
		// asked with interrupts off: a call handed over after the check
		// still wakes hlt (sti takes effect after the next instruction)
		asm volatile("cli" : : : "memory");
		if (is_done(argument)) {
			break;
		}
		detail::flag(detail::is_server_halting).store(true, std::memory_order_seq_cst);
		if (!detail::is_any_waiting() && !is_output_left) {
			cpu::halt();
		}
		detail::flag(detail::is_server_halting).store(false, std::memory_order_relaxed);
		asm volatile("sti" : : : "memory");	// the kernel's work runs with them on, as at boot
		for (auto &slot : detail::slots) {
			if (detail::state_of(slot).load(std::memory_order_acquire) == detail::SlotState::WAITING) {
				detail::carry_out(slot);
				last_call = clock::monotonic();
			}
		}
		static_cast<void>(tick_functions::take_background_asked());	// it runs now
		tick_functions::run_background();
		// the log to COM1, while there is nothing else to do (a call
		// always goes first), and after a call a look for the next one;
		// at most until the next tick's work
		const auto tick = apic::ticks();
		do {
			is_output_left = serial_port::send_some();
			asm volatile("pause");
		} while ((is_output_left || clock::monotonic() - last_call < detail::SERVER_LOOKS) && !detail::is_any_waiting()
			&& !tick_functions::take_background_asked() && apic::ticks() == tick);
	}
	if ((flags & EFLAGS_IF) != 0) {
		asm volatile("sti" : : : "memory");
	}
}

QOS_CALL void serve_forever()
{
	serial_port::send_from_loop();
	serve_until([](void *) { return false; }, nullptr);
	__builtin_unreachable();
}

} // namespace qos::forwarded_calls
