#pragma once
// The last disk commands the module sent (ata::history): to find out
// afterwards which command changed sectors that nothing should have
// changed. Only AHCI commands are recorded.

#include "qos/modules/ata.h"

#include <cstdint>
#include <span>

namespace qos::storage::command_history {

// One command and how it ended: entry filled by the driver, the time and
// the caller added here
void record(ata::CommandRecord entry);

// The recorded commands, oldest first, into out as whole CommandRecords
// (out need not be aligned); how many
std::uint32_t copy(std::span<char> out);

} // namespace qos::storage::command_history
