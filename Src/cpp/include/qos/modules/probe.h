#pragma once
// The interface of the module probe (Src/modules/probe/probe_module.cpp):
// raw hardware access for programs, for investigating a machine from a
// program (sbin/probed serves it over the network, through Lua). Plain
// C++: it needs nothing from QOS. Open to programs (link against
// Output/libprobe.so) and modules.
//
// It deliberately bypasses every rule: I/O ports, MSRs, physical memory and
// every sector of every disk, and restarting the machine. A wrong MSR
// index, or a write to QKernel's code, faults in ring 0 and stops QOS.
#include <cstdint>
#include <span>

namespace probe {

// probe::port_read(port, width) -> the value read from the I/O port, width
// 1, 2 or 4 bytes (0 for another width)
std::uint32_t port_read(std::uint32_t port, std::uint32_t width);

// probe::port_write(port, width, value): writes the I/O port, width 1, 2 or
// 4 bytes (nothing for another width)
void port_write(std::uint32_t port, std::uint32_t width, std::uint32_t value);

// probe::msr_read(index, out) -> false if out isn't 8 bytes; else the MSR
// in out, low word first. An MSR the processor doesn't have faults (#GP).
[[nodiscard]] bool msr_read(std::uint32_t index, std::span<char> out);

// probe::msr_write(index, low, high): writes the MSR
void msr_write(std::uint32_t index, std::uint32_t low, std::uint32_t high);

// probe::control(number) -> CR0, CR2, CR3 or CR4 (0 for another)
std::uint32_t control(std::uint32_t number);

// probe::memory_read(address_low, address_high, out) -> whether out.size()
// bytes at that physical address could be read into out: below 4MB
// always (QKernel's own mapping), above it only what isn't usable RAM
// (devices' memory, ACPI tables, the BIOS), mapped uncached a page at a time,
// read as aligned 32-bit words (as devices want: the HPET), bytes only at
// unaligned edges
[[nodiscard]] bool memory_read(std::uint32_t address_low, std::uint32_t address_high, std::span<char> out);

// probe::memory_write(address_low, address_high, data) -> whether data
// could be written there (as memory_read, words where aligned)
[[nodiscard]] bool memory_write(std::uint32_t address_low, std::uint32_t address_high, std::span<const char> data);

// probe::disk_read(disk, lba, out) -> whether out.size() / 512 sectors from
// lba on disk (ata's numbers) could be read into out
[[nodiscard]] bool disk_read(std::uint32_t disk, std::uint32_t lba, std::span<char> out);

// probe::disk_write(disk, lba, data) -> whether data.size() / 512 sectors
// could be written at lba on disk: past every file system
[[nodiscard]] bool disk_write(std::uint32_t disk, std::uint32_t lba, std::span<const char> data);

// probe::disk_write_boot(disk, data) -> whether the 512 bytes of data
// were written to sector 0 and flushed: a stopgap for writing a partition
// table (ata::write_boot, tools/probe.py --data-partition)
[[nodiscard]] bool disk_write_boot(std::uint32_t disk, std::span<const char> data);

// probe::disk_flush(disk) -> whether the disk wrote its cache
[[nodiscard]] bool disk_flush(std::uint32_t disk);

// probe::restart(): flushes every disk and restarts the machine
// (acpi::restart: the FADT's reset register, the reset control at 0xCF9,
// the keyboard controller, a triple fault); doesn't return
void restart();

} // namespace probe
