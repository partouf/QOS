#pragma once
// A disk the module ata drives, whatever reaches it: an IDE disk through
// the legacy ports (IdeDrive, ide_drive.h), a SATA disk on an AHCI port
// (AhciPort, ahci_port.h) or one another module drives (AddedDrive,
// added_drive.h). The block cache (block_cache.h) and the
// module's exports only see this.
//
// Commands to drives that share registers must not overlap: such drives
// return the same command_lock() (an IDE channel's master and slave), and
// whoever sends a command holds it. An AHCI port has a lock of its own.

#include "qos/spinlock.h"
#include "qos/modules/ata.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::storage {

class Drive {
public:
	// Size in 512-byte sectors
	virtual std::uint64_t sectors() const = 0;
	// The model name the disk reports, without trailing spaces
	virtual std::string_view model() const = 0;
	// Its own blocks in sectors: its partition table counts in those
	virtual std::uint32_t block_sectors() const { return 1; }
	// Whether write() and flush() can work at all
	virtual bool is_writable() const { return true; }

	// count sectors from lba into buffer (false past what the drive's
	// commands reach: IDE 2^28 sectors, AHCI 2^48)
	virtual bool read(std::uint64_t lba, std::uint32_t count, void *buffer) = 0;
	// count sectors from buffer to lba on; they may stay in the disk's own
	// cache until flush()
	virtual bool write(std::uint64_t lba, std::uint32_t count, const void *buffer) = 0;
	// Everything written so far is on the medium
	virtual bool flush() = 0;

	// What the disk says about itself (ata::report) into out (REPORT_SIZE
	// bytes): the bytes it gave, 0 if none
	virtual std::uint32_t report(ata::Report kind, std::span<std::uint8_t, ata::REPORT_SIZE> out) = 0;

	// Held by the caller for every command above
	virtual SpinLock &command_lock() = 0;

protected:
	~Drive() = default;	// never deleted through this interface
};

} // namespace qos::storage
