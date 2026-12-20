#pragma once

// QKernel's module debug, kernel side (Src/cpp/kernel/modules/debug_module.cpp,
// interface qos/modules/debug.h)

#include "qos/qos.h"

namespace qos::debug {

// Register its exports as the module "debug"; before any module is loaded
QOS_CALL bool register_exports();

} // namespace qos::debug
