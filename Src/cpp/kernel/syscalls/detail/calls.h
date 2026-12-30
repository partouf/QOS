// The system calls' handlers, which syscall.cpp's carry_out calls: one
// argument word per parameter, from the caller's registers; the result is
// what the caller gets back (qos/abi/syscall.h). Pointers are the calling
// program's: each handler checks them before it reads or writes.
#pragma once

#include "qos/abi/syscall.h"

#include <cstdint>

namespace qos::syscall::detail {

// event_calls.cpp: EVENT_*, each on the running program's own mailbox and topics
std::uint32_t event_create_topic(std::uintptr_t pointer, std::uint32_t length, std::uint32_t flags);
std::uint32_t event_find_topic(std::uintptr_t pointer, std::uint32_t length);
std::uint32_t event_subscribe(std::uint32_t topic, std::uint32_t key);
std::uint32_t event_unsubscribe(std::uint32_t subscription);
std::uint32_t event_publish(std::uintptr_t pointer);
std::uint32_t event_receive(std::uintptr_t pointer);
std::uint32_t event_wait(std::uint32_t timeout);

// program_calls.cpp: EXIT, EXIT_THREAD, PROGRAM, LIMITS, RUN, COPY_PROGRAM, STATUS
std::uint32_t exit(std::uint32_t code);
std::uint32_t exit_thread(std::uint32_t exit_value);
std::uint32_t program_call();
std::uint32_t limits_call(std::uintptr_t pointer);
std::uint32_t run_call(std::uintptr_t request_pointer, std::uintptr_t number_pointer);
std::uint32_t copy_call(std::uintptr_t entry, std::uintptr_t stack, std::uint32_t sharing);
std::uint32_t status_call(std::uint32_t number, std::uintptr_t exit_code_pointer);

// memory_calls.cpp: MAP_PAGES, TOKEN
std::uint32_t map_pages_call(std::uintptr_t address, std::uint32_t count, std::uint32_t token);
std::uint32_t token_call(std::uint32_t token, std::uint32_t right);

// clock_calls.cpp: CLOCK, SET_CLOCK, INTERRUPT_AT
std::uint32_t clock_call(std::uint32_t which, std::uintptr_t pointer);
std::uint32_t set_clock_call(std::uintptr_t pointer);
std::uint32_t interrupt_at_call(std::uintptr_t entry, std::uintptr_t interrupted, std::uintptr_t time);

// linux_calls.cpp: LINUX_ENTRY, and a Linux program's call passed on to it
std::uint32_t linux_entry_call(std::uintptr_t address);
bool pass_to_linux_entry(Frame &frame);

} // namespace qos::syscall::detail
