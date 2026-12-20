// Tracing a Linux program's system calls, as strace does, without a
// rebuild: linux --trace[=WHICH] FILE, or LINUX_TRACE=WHICH in the
// environment (which the program's copies and exec keep). WHICH: all (the
// default), failed (only calls that return an error), or numbers of calls,
// separated by commas (9,10,11: mmap, mprotect, munmap in 64-bit). A line
// per call once it returns, on QOS's error stream (not the program's
// descriptor 2): the thread ([its Linux id]), the call's number, its six
// argument registers (a path as text: open, openat, stat, statx, mkdir,
// unlink, access, execve, ...), the result (an error as -N), and for read
// and write the first bytes. With all or numbers also a line as a call
// starts ("[id] > N(...)"): the last one of a thread that hangs names the
// call it waits in. A call that doesn't return (exit) has no result line.
#pragma once

#include "system_calls.h"

#include <cstdint>
#include <string_view>

namespace linux_layer::tracing {

// From now on trace what which says; false (nothing changed) if it says
// nothing that can be traced
bool start(std::string_view which);

// As a call starts (system_calls.cpp, under the lock): its line, if traced
void before(const system_calls::Registers &registers);

// Whether anything is traced
bool is_on();

// A thread that has waited long for the lock around the calls: the line
// names who holds it and in which call
void waits_for_lock(std::int32_t waiter, std::int32_t holder, std::uintptr_t call);

// After a call (system_calls.cpp, under the lock): its line, if traced
void after(const system_calls::Registers &registers, std::intptr_t result);

} // namespace linux_layer::tracing
