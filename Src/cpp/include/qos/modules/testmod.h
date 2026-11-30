#pragma once

// The interface of the ring 0 module testmod (Src/modules/test_module.cpp),
// for the module itself and for user programs that call it. Plain C++:
// it needs nothing from QOS.
//
// The module includes this header and defines the functions declared here
// as testmod::add etc. A definition whose type differs from the
// declaration doesn't compile, so the module can't drift from what
// programs see. The namespace is the module's name and each function's
// name is its export's name; a symbol is the function's mangled name:
// testmod::add(std::uint32_t, std::uint32_t) is _ZN7testmod3addEjj.
//
// User programs: the declarations are what a program calls. They become
// imports (undefined _ZN7testmod3addEjj), resolved by the kernel when the
// program is loaded and pointed at the symbol's trampoline (design in
// qos/symbols.h).
// Until that exists, calling them from a program fails to link
// (undefined reference).
//
// Every function: System V calling convention, runs in ring 0, arguments
// checked by the kernel.

#include <cstdint>

namespace testmod {

// testmod.add(a, b) -> a + b
std::uint32_t add(std::uint32_t a, std::uint32_t b);

} // namespace testmod
