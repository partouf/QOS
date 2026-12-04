#pragma once

// A device that reads fixed-size blocks by linear block number (LBA).
//
// The first implementation calls the BIOS (qos::bios::Disk); protected mode
// drivers (floppy controller, IDE, ...) can implement the same interface
// later without changing the code that uses it. There is no delete through
// this interface, so it has no virtual destructor.

#include <cstdint>

namespace qos::storage {

class BlockDevice {
public:
	virtual std::uint32_t block_size() const = 0;
	virtual std::uint32_t block_count() const = 0;

	// Read count blocks starting at block lba into buffer
	virtual bool read(std::uint32_t lba, std::uint32_t count, void *buffer) = 0;

	// Write count blocks from buffer starting at block lba; done (on the
	// medium, not in a cache) when it returns true. A read-only device
	// returns false.
	virtual bool write(std::uint32_t lba, std::uint32_t count, const void *buffer) = 0;

protected:
	~BlockDevice() = default;
};

} // namespace qos::storage
