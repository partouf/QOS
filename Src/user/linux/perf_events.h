// perf_event_open (Docs/LinuxPrograms.md, "Performance counters"): a
// descriptor that counts an event of the program's own processor, on the
// module perf's counters (perf::claim, read with rdpmc), or its time; read,
// ioctl (enable, disable, reset, id) and close on it
#pragma once

#include <cstdint>

namespace linux_layer::perf_events {

// perf_event_open(attributes, pid, cpu, group, flags): a new descriptor,
// or minus Linux's error. pid: this process (0 or its own); cpu: -1 or 0,
// the one processor it sees (sched_getaffinity, getcpu); no samples
std::int32_t open(const void *attributes, std::int32_t pid, std::int32_t cpu, std::int32_t group, std::uint32_t flags);

// Whether descriptor is one of them
bool is_event(std::uint32_t descriptor);

// ioctl on one: PERF_EVENT_IOC_ENABLE, DISABLE, RESET (with
// PERF_IOC_FLAG_GROUP: its whole group) and ID
std::int32_t control(std::uint32_t descriptor, std::uint32_t request, void *argument);

// Before exec: the events with enable_on_exec start counting
void enable_for_exec();

} // namespace linux_layer::perf_events
