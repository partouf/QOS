#pragma once
// One BCM5709/5716 as registers (chip.cpp): its BAR0 window, the chip's
// internal space through the register window, the bootcode's shared
// memory, connection contexts, the PHY over MDIO and the handshake with
// the bootcode. No policy: bring_up.cpp, link.cpp and card.cpp decide
// what to write.

#include "qos/spinlock.h"

#include <cstdint>
#include <optional>

namespace bce::chip {

// Where the chip is on PCI
struct Location {
	std::uint8_t bus;
	std::uint8_t slot;
	std::uint8_t function;
};

class Chip {
public:
	Chip(std::uintptr_t registers, Location location);

	const Location &location() const;

	// BAR0 (mapped), 32 bits, and the 16-bit mailbox writes
	std::uint32_t read(std::uint32_t offset) const;
	void write(std::uint32_t offset, std::uint32_t value) const;
	void write16(std::uint32_t offset, std::uint16_t value) const;
	void set_bits(std::uint32_t offset, std::uint32_t bits) const;
	void clear_bits(std::uint32_t offset, std::uint32_t bits) const;

	// The PCI configuration word that turns the register window on (again
	// after a reset)
	void enable_window() const;

	// The chip's internal space through the register window
	std::uint32_t read_internal(std::uint32_t address);
	void write_internal(std::uint32_t address, std::uint32_t value);

	// The bootcode's shared memory, once found (find_shared_memory)
	void find_shared_memory();
	std::uint32_t shared_base() const;
	std::uint32_t read_shared(std::uint32_t offset);
	void write_shared(std::uint32_t offset, std::uint32_t value);

	// For the boot processor's background work: the same, false (nothing
	// written) if another holds the window
	bool try_write_shared(std::uint32_t offset, std::uint32_t value);
	std::optional<std::uint32_t> try_read_shared(std::uint32_t offset);

	// A word of a connection's context; false if the chip didn't take it
	bool write_context(std::uint32_t connection, std::uint32_t offset, std::uint32_t value) const;

	// A PHY register over MDIO; nullopt / false if the PHY doesn't answer.
	// The try_ forms give up at once if another is using MDIO.
	std::optional<std::uint16_t> read_phy(std::uint32_t reg);
	bool write_phy(std::uint32_t reg, std::uint16_t value);
	std::optional<std::uint16_t> try_read_phy(std::uint32_t reg);

	// One message to the bootcode (code | step, registers.h) and its
	// answer; false if it didn't answer within a second (then, except
	// before a reset, it is told the driver gave up). Its answer word is
	// kept for the diagnostics.
	bool tell_bootcode(std::uint32_t message);
	std::uint32_t last_bootcode_answer() const;

	// The driver's heartbeat to the bootcode (shared memory), for the
	// background work; false if the window was busy
	bool pulse();

private:
	std::uint32_t mdio_transaction(std::uint32_t command) const;	// MDIO lock held

	std::uintptr_t registers_;
	Location location_;
	std::uint32_t shared_base_ = 0;
	std::uint16_t message_sequence_ = 0;
	std::uint16_t pulse_sequence_ = 0;
	std::uint32_t last_answer_ = 0;
	qos::SpinLock window_lock_;	// the register window: an address, then the data
	qos::SpinLock mdio_lock_;
};

// Spin at least milliseconds (whole ones: the clock's unit)
void wait_milliseconds(std::uint32_t milliseconds);

} // namespace bce::chip
