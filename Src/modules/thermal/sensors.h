#pragma once
// The temperature sensors thermal knows (sensors.cpp): on an AMD processor
// of families 10h-16h (amd_temperature.h), one per node, found by its north
// bridge's function 3 on PCI bus 0 (device 0x18 + node, through the module
// pci). The list doesn't change after find(), so reading it needs no lock;
// every read of a temperature reads the register anew. What it found goes
// to COM1: "thermal: AMD family 14h node 0, 61.5 C".

#include <cstdint>
#include <optional>
#include <span>

namespace thermal::sensors {

void find();
std::uint32_t count();
std::optional<std::int32_t> millicelsius(std::uint32_t sensor);	// nothing: no such sensor
// "AMD family 14h node 0", cut to out; its length (0: no such sensor)
std::uint32_t name(std::uint32_t sensor, std::span<char> out);

} // namespace thermal::sensors
