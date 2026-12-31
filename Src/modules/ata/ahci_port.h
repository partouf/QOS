#pragma once
// A SATA disk on one port of an AHCI controller, as a Drive (see
// ahci_registers.h for the hardware's side).
//
// Kept simple: one command at a time in slot 0, no NCQ, no interrupts (it
// polls PxCI, as the IDE side polls its status), 48-bit LBA commands
// only (every SATA disk has them). The data goes through a bounce buffer
// of its own (DMA memory, physically contiguous), so callers' buffers can
// be anywhere: a transfer is cut into commands of at most BOUNCE_SIZE.
//
// The port is expected as the firmware leaves it: link up and the device's
// signature in PxSIG (has_disk). No port reset (COMRESET) yet.

#include "ahci_registers.h"
#include "drive.h"
#include "logical_sectors.h"
#include "qos/modules/ata.h"

#include <cstdint>
#include <string_view>

namespace qos::storage {

class AhciPort final : public Drive, private logical_sectors::Commands {
public:
	static constexpr std::uint32_t BOUNCE_SIZE = 64 * 1024;

	// registers: the port's 0x80 bytes of the controller's mapped ABAR
	explicit AhciPort(std::uintptr_t registers) : registers_{registers} {}

	// Whether a disk is attached there (link up, an ATA signature); sends nothing
	static bool has_disk(std::uintptr_t registers);

	// Stop the port, give it its memory, start it and IDENTIFY the disk;
	// false if it can't be used
	bool start();

	std::uint64_t sectors() const override;
	std::string_view model() const override;
	std::uint32_t block_sectors() const override;
	bool read(std::uint64_t lba, std::uint32_t count, void *buffer) override;
	bool write(std::uint64_t lba, std::uint32_t count, const void *buffer) override;
	bool flush() override;
	std::uint32_t report(ata::Report kind, std::span<std::uint8_t, ata::REPORT_SIZE> out) override;
	SpinLock &command_lock() override;

private:
	std::span<std::uint8_t> buffer() override;
	bool read_blocks(std::uint64_t block, std::uint32_t blocks) override;
	bool write_blocks(std::uint64_t block, std::uint32_t blocks) override;

	std::uint32_t read_register(std::uint32_t offset) const;
	void write_register(std::uint32_t offset, std::uint32_t value);
	// Wait until none of bits is set in the register; false after timeout_ms
	bool wait_until_clear(std::uint32_t offset, std::uint32_t bits, std::uint32_t timeout_ms) const;

	bool stop_engine();
	void start_engine();

	// Run one ATA command in slot 0 on bytes of the bounce buffer (0: no
	// data) and wait for it; false if the device reports an error or
	// doesn't finish in time (the port is then restarted)
	bool run(std::uint8_t command, std::uint64_t lba, std::uint32_t count, std::uint32_t bytes, bool is_write,
		std::uint8_t features = 0);
	bool identify();
	std::uint32_t first_word(std::uint32_t bytes) const;	// the bounce buffer's first 4 bytes (0 without data)
	void record_state(ata::CommandRecord &record) const;

	std::uintptr_t registers_;
	ahci::CommandHeader *command_list_ = nullptr;
	ahci::CommandTable *command_table_ = nullptr;
	std::uint8_t *bounce_ = nullptr;
	std::uint64_t sectors_ = 0;
	std::uint32_t block_sectors_ = 1;
	char model_[40] = {};
	std::uint32_t model_length_ = 0;
	SpinLock lock_;
	// What run() wrote for the last command, to compare with what is there afterwards
	ahci::CommandHeader written_header_ = {};
	ahci::PrdEntry written_prd_ = {};
	ahci::RegisterFis written_fis_ = {};
};

} // namespace qos::storage
