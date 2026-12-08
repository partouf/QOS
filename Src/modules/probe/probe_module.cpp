// The module probe: raw hardware access for programs (interface
// qos/modules/probe.h). I/O ports, MSRs, control registers, physical
// memory (below 4MB through QKernel's own mapping, above it a page at a
// time through memory::map_device, each page mapped once and kept), the
// disks' sectors through ata, and restarting the machine.
#include "qos/modules/probe.h"
#include "qos/modules/ata.h"
#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/abi/module_api.h"
#include "qos/cpuid.h"
#include "qos/io.h"
#include "qos/memory.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <span>

namespace probe::detail {

constexpr std::uint64_t LOW_MEMORY_END = 0x400000;	// QKernel maps 0 .. 4MB as it is
constexpr std::uint64_t PAGE_SIZE = 4096;
constexpr std::uint32_t SECTOR_SIZE = 512;
constexpr std::uint32_t MAPPED_PAGES_MAX = 512;	// 2MB of the device window (32MB)

constexpr std::uint16_t RESET_CONTROL = 0xCF9;
constexpr std::uint8_t RESET_FULL = 0x06;	// a hard reset (bit 1), carried out (bit 2)
constexpr std::uint16_t KEYBOARD_STATUS = 0x64;
constexpr std::uint8_t KEYBOARD_INPUT_FULL = 1u << 1;
constexpr std::uint8_t KEYBOARD_PULSE_RESET = 0xFE;

struct MappedPage {
	std::uint64_t physical;
	std::uintptr_t address;
};

qos::SpinLock mapped_lock;	// mapped_pages, mapped_count
MappedPage mapped_pages[MAPPED_PAGES_MAX];
std::uint32_t mapped_count;

// Where the page at physical (page aligned, at or above 4MB) can be
// reached, 0 if nowhere
std::uintptr_t mapped_page(const std::uint64_t physical)
{
	const qos::SpinLock::Hold hold{mapped_lock};
	for (std::uint32_t i = 0; i < mapped_count; ++i) {
		if (mapped_pages[i].physical == physical) {
			return mapped_pages[i].address;
		}
	}
	if (mapped_count == MAPPED_PAGES_MAX) {
		return 0;
	}
	const auto address = memory::map_device(static_cast<std::uint32_t>(physical),
		static_cast<std::uint32_t>(physical >> 32), static_cast<std::uint32_t>(PAGE_SIZE));
	if (address != 0) {
		mapped_pages[mapped_count++] = MappedPage{physical, address};
	}
	return address;
}

// Calls copy(address, offset, length) for each piece of [physical,
// physical + size) within one page; false if a page can't be reached
template <typename Copy>
bool each_piece(std::uint64_t physical, const std::uint32_t size, const Copy &copy)
{
	std::uint32_t done = 0;
	while (done < size) {
		const auto page = physical & ~(PAGE_SIZE - 1);
		const auto in_page = static_cast<std::uint32_t>(physical - page);
		const auto room = static_cast<std::uint32_t>(PAGE_SIZE) - in_page;
		const auto length = size - done < room ? size - done : room;
		// below 4MB the address is the physical one (0 included)
		const auto base = page < LOW_MEMORY_END ? static_cast<std::uintptr_t>(page) : mapped_page(page);
		if (base == 0 && page >= LOW_MEMORY_END) {
			return false;
		}
		copy(reinterpret_cast<volatile std::uint8_t *>(base + in_page), done, length);
		done += length;
		physical += length;
	}
	return true;
}

// Whether whole 32-bit words can be used from address on (aligned, and at
// least one left)
bool is_word_aligned(volatile std::uint8_t *address, const std::uint32_t left)
{
	return (reinterpret_cast<std::uintptr_t>(address) & 3) == 0 && left >= 4;
}

std::uint64_t physical_of(const std::uint32_t low, const std::uint32_t high)
{
	return std::uint64_t{high} << 32 | low;
}

} // namespace probe::detail

std::uint32_t probe::port_read(const std::uint32_t port, const std::uint32_t width)
{
	const auto number = static_cast<std::uint16_t>(port);
	switch (width) {
	case 1: return qos::inb(number);
	case 2: return qos::inw(number);
	case 4: return qos::inl(number);
	default: return 0;
	}
}

void probe::port_write(const std::uint32_t port, const std::uint32_t width, const std::uint32_t value)
{
	const auto number = static_cast<std::uint16_t>(port);
	switch (width) {
	case 1: qos::outb(number, static_cast<std::uint8_t>(value)); break;
	case 2: qos::outw(number, static_cast<std::uint16_t>(value)); break;
	case 4: qos::outl(number, value); break;
	default: break;
	}
}

bool probe::msr_read(const std::uint32_t index, const std::span<char> out)
{
	if (out.size() != 8) {
		return false;
	}
	const auto value = qos::cpuid::read_msr(index);
	for (std::uint32_t i = 0; i < 8; ++i) {
		out[i] = static_cast<char>(value >> (8 * i));
	}
	return true;
}

void probe::msr_write(const std::uint32_t index, const std::uint32_t low, const std::uint32_t high)
{
	qos::cpuid::write_msr(index, detail::physical_of(low, high));
}

std::uint32_t probe::control(const std::uint32_t number)
{
	std::uint32_t value = 0;
	switch (number) {
	case 0: asm volatile("mov %0, cr0" : "=r"(value)); break;
	case 2: asm volatile("mov %0, cr2" : "=r"(value)); break;
	case 3: asm volatile("mov %0, cr3" : "=r"(value)); break;
	case 4: asm volatile("mov %0, cr4" : "=r"(value)); break;
	default: break;
	}
	return value;
}

bool probe::memory_read(const std::uint32_t address_low, const std::uint32_t address_high, const std::span<char> out)
{
	return detail::each_piece(detail::physical_of(address_low, address_high), static_cast<std::uint32_t>(out.size()),
		[&](volatile std::uint8_t *source, const std::uint32_t offset, const std::uint32_t length) {
			std::uint32_t i = 0;
			for (; i < length && !detail::is_word_aligned(source + i, length - i); ++i) {
				out[offset + i] = static_cast<char>(source[i]);
			}
			for (; i + 4 <= length; i += 4) {	// devices' registers want whole words (the HPET)
				const std::uint32_t word = *reinterpret_cast<volatile std::uint32_t *>(source + i);
				memcpy(&out[offset + i], &word, 4);
			}
			for (; i < length; ++i) {
				out[offset + i] = static_cast<char>(source[i]);
			}
		});
}

bool probe::memory_write(const std::uint32_t address_low, const std::uint32_t address_high, const std::span<const char> data)
{
	return detail::each_piece(detail::physical_of(address_low, address_high), static_cast<std::uint32_t>(data.size()),
		[&](volatile std::uint8_t *target, const std::uint32_t offset, const std::uint32_t length) {
			std::uint32_t i = 0;
			for (; i < length && !detail::is_word_aligned(target + i, length - i); ++i) {
				target[i] = static_cast<std::uint8_t>(data[offset + i]);
			}
			for (; i + 4 <= length; i += 4) {
				std::uint32_t word = 0;
				memcpy(&word, &data[offset + i], 4);
				*reinterpret_cast<volatile std::uint32_t *>(target + i) = word;
			}
			for (; i < length; ++i) {
				target[i] = static_cast<std::uint8_t>(data[offset + i]);
			}
		});
}

bool probe::disk_read(const std::uint32_t disk, const std::uint32_t lba, const std::span<char> out)
{
	const auto count = static_cast<std::uint32_t>(out.size() / detail::SECTOR_SIZE);
	return count != 0
		&& ata::read(static_cast<ata::Disk>(disk), lba, count, std::as_writable_bytes(out.first(count * detail::SECTOR_SIZE)));
}

bool probe::disk_write(const std::uint32_t disk, const std::uint32_t lba, const std::span<const char> data)
{
	const auto count = static_cast<std::uint32_t>(data.size() / detail::SECTOR_SIZE);
	return count != 0 && ata::write(static_cast<ata::Disk>(disk), lba, count, std::as_bytes(data.first(count * detail::SECTOR_SIZE)));
}

bool probe::disk_flush(const std::uint32_t disk)
{
	return ata::flush(static_cast<ata::Disk>(disk));
}

void probe::restart()
{
	debug::log("probe: restarting\n");
	asm volatile("cli");
	qos::outb(detail::RESET_CONTROL, detail::RESET_FULL);
	for (std::uint32_t i = 0; i < 100000 && (qos::inb(detail::KEYBOARD_STATUS) & detail::KEYBOARD_INPUT_FULL) != 0; ++i) {
	}
	qos::outb(detail::KEYBOARD_STATUS, detail::KEYBOARD_PULSE_RESET);
	// a triple fault: no interrupt table, then an interrupt
	const struct [[gnu::packed]] {
		std::uint16_t limit;
		std::uint32_t base;
	} empty{0, 0};
	asm volatile("lidt %0; int3" : : "m"(empty));
	for (;;) {
		asm volatile("hlt");
	}
}

namespace probe::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<probe::port_read>("port_read"),
	qos::module_api::export_function<probe::port_write>("port_write"),
	qos::module_api::export_function<probe::msr_read>("msr_read"),
	qos::module_api::export_function<probe::msr_write>("msr_write"),
	qos::module_api::export_function<probe::control>("control"),
	qos::module_api::export_function<probe::memory_read>("memory_read"),
	qos::module_api::export_function<probe::memory_write>("memory_write"),
	qos::module_api::export_function<probe::disk_read>("disk_read"),
	qos::module_api::export_function<probe::disk_write>("disk_write"),
	qos::module_api::export_function<probe::disk_flush>("disk_flush"),
	qos::module_api::export_function<probe::restart>("restart"),
};

} // namespace probe::detail

QOS_MODULE("probe", probe::detail::EXPORTS, nullptr);
