#pragma once

// The interface of the ring 0 module fs (Src/modules/fs/): files, the QOS
// way rather than POSIX. Built up function by function. Plain C++: it
// needs nothing from QOS.
//
// The module includes this header and defines the functions declared
// here; programs call them like any function (imports bound by QKernel,
// see qos/modules/testmod.h). Paths are std::string_view: the kernel
// checks that the text lies in the calling program's memory.
//
// For now the files are the ones stage 2 loaded at boot (the kernel hands
// them to the module); a real disk driver comes later. Paths are plain
// names: "Hello".

#include <string_view>

namespace fs {

// fs::exists(path) -> whether there is a file with this name
bool exists(std::string_view path);

} // namespace fs
