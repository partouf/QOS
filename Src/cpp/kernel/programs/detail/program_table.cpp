// The programs started with run() (see program_table.h)
#include "program_table.h"

#include "qos/kernel/apic.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/threads.h"

#include <atomic>
#include <cstdint>
#include <string_view>

namespace qos::programs::detail {

constinit GrowingTable<ProgramEntry> entries;
std::uint32_t starts;

std::atomic_ref<ProgramState> state_of(ProgramEntry &entry)
{
	return std::atomic_ref<ProgramState>{entry.state};
}

std::uint32_t next_start()
{
	return ++starts;
}

void free_ended_programs()
{
	for (auto &entry : entries) {
		if (state_of(entry).load(std::memory_order_acquire) == ProgramState::ENDED) {
			program::free_memory(entry.program);
			state_of(entry).store(ProgramState::FINISHED, std::memory_order_relaxed);
		}
	}
}

ProgramEntry *take_entry()
{
	ProgramEntry *oldest = nullptr;
	for (auto &entry : entries) {
		const auto state = state_of(entry).load(std::memory_order_acquire);
		if (state == ProgramState::FREE) {
			return &entry;
		}
		if (state == ProgramState::FINISHED && (oldest == nullptr || entry.started < oldest->started)) {
			oldest = &entry;
		}
	}
	if (oldest != nullptr) {
		return oldest;
	}
	auto *made = entries.make();
	if (made == nullptr) {
		return nullptr;
	}
	entries.append(*made);	// FREE: readers on other cores skip it
	return &made->item;
}

ProgramEntry *running_entry(const std::uint32_t number)
{
	for (auto &entry : entries) {
		if (state_of(entry).load(std::memory_order_acquire) == ProgramState::RUNNING && entry.program.number == number) {
			return &entry;
		}
	}
	return nullptr;
}

void ask_to_end(ProgramEntry &entry, const std::uint32_t exit_code)
{
	threads::ask_to_end(entry.program, exit_code);
	apic::send_ipi(cpu::get(entry.cpu).apic_id, apic::END_VECTOR);
}

bool is_started_from(const std::uint32_t number, const std::uint32_t ancestor)
{
	auto *entry = running_entry(number);
	while (entry != nullptr) {
		const auto parent = entry->program.parent;
		if (parent == ancestor) {
			return true;
		}
		entry = parent == ::programs::NONE || parent >= entry->program.number ? nullptr : running_entry(parent);
	}
	return false;
}

bool may_end(const std::uint32_t caller, const std::uint32_t number)
{
	if (is_started_from(number, caller)) {
		return true;
	}
	const auto *ender = running_entry(caller);
	const auto *ended = running_entry(number);
	return ender != nullptr && ended != nullptr && ender->program.clearance <= ::programs::CLEARANCE_DAEMONS
		&& ended->program.clearance >= ender->program.clearance;
}

void add_to_command(ProgramEntry &entry, const std::string_view text)
{
	for (const char c : text) {
		if (entry.command_length == sizeof(entry.command)) {
			return;
		}
		entry.command[entry.command_length++] = c >= ' ' && c <= '~' ? c : '?';
	}
}

} // namespace qos::programs::detail
