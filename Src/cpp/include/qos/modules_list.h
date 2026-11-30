#pragma once

// QKernel's module modules, kernel side (Src/cpp/kernel/modules_module.cpp,
// interface qos/modules/modules.h)

#include "qos/qos.h"

namespace qos::modules_list {

// Register the exports as the module "modules"; before any module is loaded
QOS_CALL bool register_exports();

} // namespace qos::modules_list
