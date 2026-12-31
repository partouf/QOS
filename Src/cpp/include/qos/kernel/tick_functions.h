#pragma once

// Functions of modules that run on every timer tick of the boot processor
// (QKernel, Src/cpp/kernel/time/tick_functions.cpp): a driver without
// interrupts of its own polls its device there (the module usb). They run
// in the timer interrupt (apic::handle_timer), with interrupts off, 100
// times a second, in the order they were added; they stay for good.
//
// Background functions are the same, but run outside the interrupt: on
// the boot processor between the system calls it carries out
// (forwarded_calls::serve_until), interrupts on, after every wake-up (at
// least every tick), so they may wait on a device (a disk write); they
// take locks only with try_lock (the boot processor may be inside a call
// that holds one).

#include "qos/qos.h"

#include <cstdint>

namespace qos::tick_functions {

constexpr std::uint32_t MAX = 16;

using Function = void (*)(std::uintptr_t argument);

// function(argument) from the next tick on; false if MAX are there already
QOS_CALL bool add(Function function, std::uintptr_t argument);

// Every function added, once: the timer interrupt
QOS_CALL void run_all();

// function(argument) as a background function from now on; false if MAX
// are there already
QOS_CALL bool add_background(Function function, std::uintptr_t argument);

// Every background function, once: forwarded_calls::serve_until
QOS_CALL void run_background();

// The background functions wanted before the next tick (a device's
// interrupt: device_interrupts::handle), from any processor, also in an
// interrupt; whether they were, taken back (serve_until)
QOS_CALL void ask_for_background();
QOS_CALL bool take_background_asked();

} // namespace qos::tick_functions
