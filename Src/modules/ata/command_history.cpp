// The last disk commands (command_history.h)
#include "command_history.h"
#include "qos/spinlock.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <cstring>

#include <cstdint>
#include <span>

namespace qos::storage::command_history::detail {

constinit ata::CommandRecord records[ata::HISTORY_SIZE] = {};
std::uint32_t recorded = 0;	// ever: the next goes to recorded % HISTORY_SIZE
constinit SpinLock lock;

} // namespace qos::storage::command_history::detail

namespace qos::storage::command_history {

void record(ata::CommandRecord entry)
{
	entry.milliseconds = uptime::milliseconds();
	entry.program = programs::current();
	const SpinLock::Hold hold{detail::lock};
	detail::records[detail::recorded % ata::HISTORY_SIZE] = entry;
	++detail::recorded;
}

std::uint32_t copy(const std::span<char> out)
{
	const SpinLock::Hold hold{detail::lock};
	const std::uint32_t kept = detail::recorded < ata::HISTORY_SIZE ? detail::recorded : ata::HISTORY_SIZE;
	const std::uint32_t first = detail::recorded - kept;
	std::uint32_t copied = 0;
	for (; copied < kept && (copied + 1) * sizeof(ata::CommandRecord) <= out.size(); ++copied) {
		memcpy(out.data() + copied * sizeof(ata::CommandRecord), &detail::records[(first + copied) % ata::HISTORY_SIZE],
			sizeof(ata::CommandRecord));
	}
	return copied;
}

} // namespace qos::storage::command_history
