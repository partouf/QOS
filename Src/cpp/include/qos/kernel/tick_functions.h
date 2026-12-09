#pragma once

// Functions of modules that run on every timer tick of the boot processor
// (QKernel, Src/cpp/kernel/tick_functions.cpp): a driver without
// interrupts of its own polls its device there (the module usb). They run
// in the timer interrupt (apic::handle_timer), with interrupts off, 100
// times a second, in the order they were added; they stay for good.

#include "qos/qos.h"

#include <cstdint>

namespace qos::tick_functions {

constexpr std::uint32_t MAX = 8;

using Function = void (*)(std::uintptr_t argument);

// function(argument) from the next tick on; false if MAX are there already
QOS_CALL bool add(Function function, std::uintptr_t argument);

// Every function added, once: the timer interrupt
QOS_CALL void run_all();

} // namespace qos::tick_functions
