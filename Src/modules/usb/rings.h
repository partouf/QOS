#pragma once

// xHCI rings (4.9): a page of 16-byte TRBs in DMA memory. A producer ring
// (the command ring, an endpoint's transfer ring) is filled by us and ends
// in a link TRB back to its start; the event ring is filled by the
// controller. Each side knows which TRBs are new by their cycle bit, which
// flips every time round.

#include <cstdint>

namespace usb::xhci {

struct Trb {
	std::uint32_t parameter_low;
	std::uint32_t parameter_high;
	std::uint32_t status;
	std::uint32_t control;
};
static_assert(sizeof(Trb) == 16);

constexpr std::uint32_t RING_BYTES = 4096;
constexpr std::uint32_t RING_TRBS = RING_BYTES / sizeof(Trb);

class ProducerRing {
public:
	// Its page; false if there is no DMA memory
	bool start();

	// trb (its cycle bit left 0) in the next place; the physical address
	// where it went (what the controller's events name)
	std::uint32_t push(const Trb &trb);

	// Where the next TRB goes, with the cycle bit it will get: for Set TR
	// Dequeue Pointer after an endpoint halted, and the dequeue pointer
	// the controller starts at
	std::uint32_t dequeue_pointer() const;

private:
	volatile Trb *trbs_ = nullptr;
	std::uint32_t physical_ = 0;
	std::uint32_t enqueue_ = 0;
	bool cycle_ = true;
};

class EventRing {
public:
	// Its page and the one-entry segment table; false if there is no DMA
	// memory
	bool start();

	// The next event, if the controller wrote one; consumed
	bool next(Trb &event);

	std::uint32_t segment_table() const { return table_physical_; }
	std::uint32_t dequeue_pointer() const;	// for ERDP

private:
	volatile Trb *trbs_ = nullptr;
	std::uint32_t physical_ = 0;
	std::uint32_t table_physical_ = 0;
	std::uint32_t dequeue_ = 0;
	bool cycle_ = true;
};

// A page of zeroed DMA memory: its address, and its physical one in
// *physical; 0 if there is none
std::uintptr_t allocate_page(std::uint32_t &physical);

} // namespace usb::xhci
