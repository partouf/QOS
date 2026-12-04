#pragma once

// QKernel's module programs, kernel side (Src/cpp/kernel/programs_module.cpp,
// interface qos/modules/programs.h)

#include "qos/qos.h"

#include <cstdint>

namespace qos::programs {

// Create the topic programs::TOPIC and register the exports as the module
// "programs"; after events, before any module is loaded
QOS_CALL bool register_exports();

// Publish programs::ENDED for the program with this number (program::unload)
QOS_CALL void announce_end(std::uint32_t id);

} // namespace qos::programs
