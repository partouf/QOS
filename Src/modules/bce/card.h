#pragma once
// One BCM5709/5716 port as a qos::net::NetworkDevice (card.cpp): brought up
// with bring_up.cpp, then frames through two chains of buffer descriptors
// in host pages (receive and send), the chip's progress read from the
// status block it writes. Its interrupts are messages (MSI); without
// them, or when they turn out not to arrive, it is polled. The boot
// processor's background work (look_after) arms the next interrupt, keeps
// the bootcode's heartbeat, follows the link and reports what goes wrong.

#include "chip.h"
#include "firmware_file.h"
#include "interrupt_watch.h"
#include "link.h"

#include "qos/net/network_device.h"
#include "qos/spinlock.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace bce::card {

constexpr std::uint32_t BDS_PER_PAGE = 256;	// 16 bytes each; the last points to the next page
constexpr std::uint32_t RECEIVE_PAGES = 4;
constexpr std::uint32_t SEND_PAGES = 2;
constexpr std::uint32_t RECEIVE_BDS = RECEIVE_PAGES * BDS_PER_PAGE;
constexpr std::uint32_t SEND_BDS = SEND_PAGES * BDS_PER_PAGE;
constexpr std::uint32_t CONTEXT_PAGES = 2;	// registers::CONTEXT_BYTES in 4KB pages

class Card final : public qos::net::NetworkDevice {
public:
	Card(std::uintptr_t registers, chip::Location location, std::uint32_t number);

	// Bring the chip up and start receiving and sending; false (with the
	// reason on the screen) if a step fails. has_messages: its interrupt is
	// attached (interrupts::attach, pci::enable_msi).
	bool start(const firmware::Firmware &firmware, bool has_messages);

	qos::net::MacAddress mac_address() const override;
	bool is_link_up() const override;
	bool is_polled() const override;
	bool send(std::span<const std::byte> frame) override;
	std::uint32_t receive(std::span<std::byte> buffer) override;

	// In the interrupt: nothing but noted, look_after arms the next one
	void on_interrupt();

	// On the boot processor, often (uptime::in_background): the heartbeat,
	// the link, and reports of trouble; never waits for a lock
	void look_after();

private:
	bool allocate_memory();
	void start_receive_filter(bool has_management) const;
	bool start_receiving();
	bool start_sending();
	void start_phy();
	std::uint16_t hardware_receive_consumer() const;
	std::uint16_t hardware_send_consumer() const;
	void reclaim_sent();	// send lock held
	std::uint16_t status_index() const;
	void enable_interrupts();
	void arm_interrupt() const;
	void acknowledge_interrupt();
	void watch_interrupts();
	void watch_link();
	void watch_sending(std::uint32_t now);
	void watch_status_block();

	chip::Chip chip_;
	std::uint32_t number_;
	qos::net::MacAddress mac_{};
	bool is_started_ = false;	// only atomically
	bool has_link_ = false;	// only atomically
	link::State link_{};

	// host memory, page-aligned (virtual addresses)
	std::uintptr_t status_block_ = 0;
	std::uintptr_t statistics_block_ = 0;
	std::uintptr_t context_pages_ = 0;
	std::uintptr_t receive_chain_ = 0;	// RECEIVE_PAGES pages of BDs
	std::uintptr_t receive_buffers_ = 0;	// a buffer per BD (those of the page pointers unused)
	std::uintptr_t send_chain_ = 0;
	std::uintptr_t send_buffers_ = 0;

	// receive side: the chip owns every usable BD; one handed back as soon
	// as its frame is copied out
	qos::SpinLock receive_lock_;
	std::uint16_t receive_consumer_ = 0;	// counters as the chip counts: page pointers skipped, wrapping at 2^16
	std::uint16_t receive_producer_ = 0;
	std::uint32_t receive_bytes_ = 0;	// the bytes of buffer given to the chip, ever (wrapping)
	std::uint32_t frames_received_ = 0;	// only atomically

	// send side
	qos::SpinLock send_lock_;
	std::uint16_t send_consumer_ = 0;
	std::uint16_t send_producer_ = 0;
	std::uint32_t send_bytes_ = 0;
	std::uint32_t sends_in_flight_ = 0;
	std::uint32_t frames_sent_ = 0;	// handed to the chip

	// interrupts; the first three only atomically
	bool has_interrupts_ = false;	// they are on, and arrive
	bool is_interrupt_noted_ = false;	// one came, the next isn't armed yet
	std::uint32_t interrupts_ = 0;
	std::uint16_t noted_index_ = 0;	// of the status block, at that interrupt
	std::uint16_t acknowledged_index_ = 0;
	interrupt_watch::Watch interrupt_watch_;

	// the background work's own
	std::uint32_t last_look_ = 0;
	std::uint32_t last_pulse_ = 0;
	std::uint32_t hc_command_ = 0;
	std::uint16_t watched_send_consumer_ = 0;
	std::uint32_t send_stuck_since_ = 0;
	bool has_reported_stuck_ = false;
	bool has_reported_first_receive_ = false;
	bool has_reported_first_send_ = false;
	std::uint32_t reported_attention_ = 0;
	std::uint32_t failed_pulses_ = 0;
};

} // namespace bce::card
