#pragma once

// A device's pair of bulk endpoints and its requests (usb::BulkDevice), as
// the driver of USB disks (storage.h) uses them, whatever controller the
// device is on (xhci_bulk.h). One thread at a time, which may rest meanwhile:
// no locks held. Addresses are physical, of DMA memory (memory::allocate_dma).

#include <cstdint>
#include <optional>

namespace usb {

class BulkDevice {
public:
	enum class Outcome : std::uint8_t {
		DONE,
		STALLED,	// the device refuses: recover() before the next
		FAILED,		// no answer, or an error on the wire
	};
	struct Moved {
		Outcome outcome;
		std::uint32_t bytes;
	};
	static constexpr std::uint32_t MOST_BYTES = 64 * 1024;	// of one transfer

	virtual Moved send(std::uint32_t physical, std::uint32_t bytes, std::uint32_t milliseconds) = 0;
	virtual Moved receive(std::uint32_t physical, std::uint32_t bytes, std::uint32_t milliseconds) = 0;
	// Both endpoints ready again after STALLED or FAILED; false if the device
	// doesn't answer
	virtual bool recover() = 0;

	// A control request without data; whether it was accepted
	virtual bool request(std::uint8_t type, std::uint8_t request, std::uint16_t value, std::uint16_t index) = 0;
	// One that answers with a byte
	virtual std::optional<std::uint8_t> ask_byte(std::uint8_t type, std::uint8_t request, std::uint16_t value,
		std::uint16_t index) = 0;

protected:
	~BulkDevice() = default;
};

} // namespace usb
