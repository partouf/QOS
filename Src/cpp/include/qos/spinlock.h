#pragma once

// A spinlock (ring 0: QKernel and modules; Src/cpp/common/spinlock.cpp,
// which every module is linked with): one word that several processors can
// share; a processor that finds it taken waits in a loop ("spins") until
// the holder releases it (Docs/SMP.md, milestone 3).
//
//   qos::SpinLock lock;	// a global: constant-initialised, no constructor runs
//   {
//       const qos::SpinLock::Hold hold{lock};
//       ... only one processor at a time here, and no interrupt ...
//   }
//
// Hold switches interrupts off before it takes the lock (and restores them
// after releasing it): otherwise an interrupt handler on the same processor
// that wants the same lock would spin forever on a lock its own processor
// holds. Not re-entrant: taking a lock the processor already holds hangs.

#include "qos/interrupts.h"

#include <cstdint>

namespace qos {

class SpinLock {
public:
	constexpr SpinLock() = default;
	SpinLock(const SpinLock &) = delete;
	SpinLock &operator=(const SpinLock &) = delete;

	// Wait until it is free and take it
	void lock();

	// Take it if it is free; whether it was
	bool try_lock();

	void unlock();

	// The lock held for a scope, with interrupts off
	class Hold {
	public:
		explicit Hold(SpinLock &lock) : lock_{lock} { lock_.lock(); }
		~Hold() { lock_.unlock(); }	// then off_ restores the interrupt flag
		Hold(const Hold &) = delete;
		Hold &operator=(const Hold &) = delete;

	private:
		interrupts::Off off_;	// first: constructed before the lock is taken
		SpinLock &lock_;
	};

	// The lock held for a scope, interrupts left as they are: for long
	// holds (a disk command) of a lock no interrupt handler takes
	class HoldKeepingInterrupts {
	public:
		explicit HoldKeepingInterrupts(SpinLock &lock) : lock_{lock} { lock_.lock(); }
		~HoldKeepingInterrupts() { lock_.unlock(); }
		HoldKeepingInterrupts(const HoldKeepingInterrupts &) = delete;
		HoldKeepingInterrupts &operator=(const HoldKeepingInterrupts &) = delete;

	private:
		SpinLock &lock_;
	};

private:
	alignas(4) std::uint32_t word_ = 0;	// 0 = free, 1 = taken
};

} // namespace qos
