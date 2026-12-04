#pragma once

// Running code in ring 3 (QKernel), entry/exit in Src/include/usermode.inc.
//
//   const auto code = qos::usermode::run(space, entry, user_stack_top);
//
// run() activates the program's address space, remembers where the kernel
// is, points the TSS at a kernel stack of
// its own (system calls and exceptions from ring 3 run on it) and IRETs to
// entry in ring 3 (CS 0x1B, SS/DS/ES/FS/GS 0x2B, interrupts disabled). The
// program ends with the EXIT system call, which makes run() return its
// exit code, after switching back to the kernel's address space. entry
// and the user stack must be in pages of space mapped with
// qos::paging::USER.

#include "qos/qos.h"
#include "qos/kernel/paging.h"

#include <cstdint>

namespace qos::usermode {

// Run code in ring 3 until it calls EXIT; returns the exit code (or
// qos::syscall::ERROR if the kernel stack for ring 3 can't be allocated)
QOS_CALL std::uint32_t run(paging::Space space, std::uintptr_t entry, std::uintptr_t user_stack_top);

// Is a ring 3 program running (that EXIT can return from)?
bool running();

// End the running program: run() returns code. Only from the EXIT system call.
[[noreturn]] QOS_CALL void exit(std::uint32_t code);

} // namespace qos::usermode
