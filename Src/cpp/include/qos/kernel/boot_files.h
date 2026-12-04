#pragma once

// The files stage 2 loaded for QKernel (BootInfo::files; the copy lives in
// kernel_main.cpp)

#include "qos/qos.h"
#include "qos/abi/boot_info.h"

#include <string_view>

namespace qos::boot_files {

// The boot file with this path ("bin/ls"), nullptr if stage 2 didn't load one
QOS_CALL const BootFile *find(std::string_view path);

} // namespace qos::boot_files
