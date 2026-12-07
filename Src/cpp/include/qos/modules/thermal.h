#pragma once
// The interface of the ring 0 module thermal (Src/modules/thermal/): the
// temperature sensors QOS can read, numbered 0 to count() - 1. Plain C++:
// it needs nothing from QOS. Open to programs (test/thermal).
//
// Supported so far: AMD processors of families 10h to 16h (Phenom,
// Athlon II, the E-350 and other APUs up to Kabini/Beema), one sensor per
// node: "Tctl", the control temperature the processor reports in its
// north bridge (PCI bus 0, device 0x18 + node, function 3, register 0xA4),
// as Linux's k10temp reads it. On those families Tctl follows the die
// temperature; it is the value the processor's own throttling goes by.
// Anything else (Intel, newer AMD, QEMU's machines) has no sensor here:
// count() is 0.
//
//   for (std::uint32_t i = 0; i < thermal::count(); ++i) {
//       const auto mc = thermal::millicelsius(i);	// 61500: 61.5 degrees C
//   }
#include <cstdint>
#include <span>

namespace thermal {

constexpr std::int32_t NO_TEMPERATURE = -2147483647 - 1;	// INT32_MIN

// thermal::count() -> how many sensors there are
std::uint32_t count();

// thermal::millicelsius(sensor) -> its temperature now, in thousandths of
// a degree Celsius (61500: 61.5 C); NO_TEMPERATURE if there is no such
// sensor
std::int32_t millicelsius(std::uint32_t sensor);

// thermal::name(sensor, out) -> the length of its name ("AMD family 14h
// node 0") written into out (cut off if out is too small); 0 if there is
// no such sensor
std::uint32_t name(std::uint32_t sensor, std::span<char> out);

} // namespace thermal
