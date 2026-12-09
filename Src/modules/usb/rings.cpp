// xHCI rings (see rings.h)
#include "rings.h"
#include "xhci_registers.h"

#include "qos/modules/memory.h"

#include <cstdint>

namespace usb::xhci::detail {

// The controller reads what a store before it wrote: TRB contents before
// the cycle bit that hands the TRB over (x86 keeps stores in order; this
// keeps the compiler from moving them)
void compiler_barrier()
{
	asm volatile("" : : : "memory");
}

} // namespace usb::xhci::detail

namespace usb::xhci {

std::uintptr_t allocate_page(std::uint32_t &physical)
{
	const auto page = memory::allocate_dma(RING_BYTES);
	physical = page != 0 ? memory::physical(page) : 0;
	return physical != 0 ? page : 0;
}

bool ProducerRing::start()
{
	const auto page = allocate_page(physical_);
	if (page == 0) {
		return false;
	}
	trbs_ = reinterpret_cast<volatile Trb *>(page);
	auto &link = trbs_[RING_TRBS - 1];
	link.parameter_low = physical_;
	link.parameter_high = 0;
	link.status = 0;
	link.control = trb_type(TRB_LINK) | TRB_TOGGLE_CYCLE;	// handed over when the ring gets there
	enqueue_ = 0;
	cycle_ = true;
	return true;
}

std::uint32_t ProducerRing::push(const Trb &trb)
{
	auto &slot = trbs_[enqueue_];
	slot.parameter_low = trb.parameter_low;
	slot.parameter_high = trb.parameter_high;
	slot.status = trb.status;
	detail::compiler_barrier();
	slot.control = (trb.control & ~TRB_CYCLE) | (cycle_ ? TRB_CYCLE : 0);
	detail::compiler_barrier();
	const auto where = physical_ + enqueue_ * static_cast<std::uint32_t>(sizeof(Trb));
	if (++enqueue_ == RING_TRBS - 1) {
		// the link TRB: chained if the TD goes on after it
		auto &link = trbs_[RING_TRBS - 1];
		link.control = trb_type(TRB_LINK) | TRB_TOGGLE_CYCLE | (trb.control & TRB_CHAIN) | (cycle_ ? TRB_CYCLE : 0);
		detail::compiler_barrier();
		cycle_ = !cycle_;
		enqueue_ = 0;
	}
	return where;
}

std::uint32_t ProducerRing::dequeue_pointer() const
{
	return (physical_ + enqueue_ * static_cast<std::uint32_t>(sizeof(Trb))) | (cycle_ ? 1u : 0u);
}

bool EventRing::start()
{
	const auto page = allocate_page(physical_);
	const auto table = allocate_page(table_physical_);
	if (page == 0 || table == 0) {
		return false;
	}
	trbs_ = reinterpret_cast<volatile Trb *>(page);
	auto *entry = reinterpret_cast<volatile std::uint32_t *>(table);	// 6.5: base (64 bits), size, reserved
	entry[0] = physical_;
	entry[1] = 0;
	entry[2] = RING_TRBS;
	entry[3] = 0;
	dequeue_ = 0;
	cycle_ = true;
	return true;
}

bool EventRing::next(Trb &event)
{
	const auto &slot = trbs_[dequeue_];
	const auto control = slot.control;
	if (((control & TRB_CYCLE) != 0) != cycle_) {
		return false;
	}
	detail::compiler_barrier();
	event.parameter_low = slot.parameter_low;
	event.parameter_high = slot.parameter_high;
	event.status = slot.status;
	event.control = control;
	if (++dequeue_ == RING_TRBS) {
		dequeue_ = 0;
		cycle_ = !cycle_;
	}
	return true;
}

std::uint32_t EventRing::dequeue_pointer() const
{
	return physical_ + dequeue_ * static_cast<std::uint32_t>(sizeof(Trb));
}

} // namespace usb::xhci
