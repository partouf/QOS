// One BCM5709/5716 port as a qos::net::NetworkDevice (card.h)
#include "card.h"

#include "bring_up.h"
#include "registers.h"
#include "report.h"

#include "qos/modules/memory.h"
#include "qos/modules/uptime.h"

#include <cstring>

namespace bce::card::detail {

constexpr std::uint32_t PAGE_SIZE = 4096;
constexpr std::uint32_t BUFFER_SIZE = 2048;	// one per BD; two in a page, so each lies in one
constexpr std::uint32_t RECEIVE_USABLE = RECEIVE_BDS - RECEIVE_PAGES;	// without the page pointers
constexpr std::uint32_t SEND_USABLE = SEND_BDS - SEND_PAGES;
constexpr std::uint32_t VLAN_HEADER = 4;
constexpr std::uint32_t CHECKSUM_SIZE = 4;	// the frame's own (FCS), left on received frames
constexpr std::uint32_t RECEIVE_LIMIT = qos::net::MAX_FRAME + VLAN_HEADER + CHECKSUM_SIZE;
constexpr std::uint32_t MIN_FRAME = 60;	// padded up to this

// A BD of the receive chain; the last of a page holds only the next page's address
struct ReceiveDescriptor {
	std::uint32_t address_high;
	std::uint32_t address_low;
	std::uint32_t length;
	std::uint32_t flags;
};
// One of the send chain
struct SendDescriptor {
	std::uint32_t address_high;
	std::uint32_t address_low;
	std::uint32_t length;	// bytes in the low half (the high half: segment size, 0)
	std::uint16_t flags;
	std::uint16_t vlan_tag;
};
static_assert(sizeof(ReceiveDescriptor) == 16 && sizeof(SendDescriptor) == 16);
constexpr std::uint32_t RECEIVE_FIRST_AND_LAST = 1u << 3 | 1u << 2;
constexpr std::uint16_t SEND_FIRST_AND_LAST = 1u << 7 | 1u << 6;

// What the chip writes before each received frame (then 2 bytes of padding)
constexpr std::uint32_t FRAME_HEADER = 16 + 2;
constexpr std::uint32_t FRAME_STATUS = 0;	// 32 bits
constexpr std::uint32_t FRAME_VLAN_TAG = 8;	// 16 bits
constexpr std::uint32_t FRAME_LENGTH = 10;	// 16 bits, with the checksum
constexpr std::uint32_t FRAME_HAS_VLAN_TAG = 1u << 6;	// taken out of the frame (management firmware wants that)
constexpr std::uint32_t FRAME_ERRORS = 0x1Fu << 17;	// checksum, PHY decode, alignment, too short, too long

// The status block (the chip writes it; 16-bit fields swapped in pairs)
constexpr std::uint32_t STATUS_ATTENTION = 0x00;
constexpr std::uint32_t STATUS_ATTENTION_ACKNOWLEDGED = 0x04;
constexpr std::uint32_t STATUS_SEND_CONSUMER = 0x0A;
constexpr std::uint32_t STATUS_RECEIVE_CONSUMER = 0x12;
constexpr std::uint32_t STATUS_INDEX = 0x36;
constexpr std::uint32_t ATTENTION_LINK = 1u << 0;

// The background work's rhythm
constexpr std::uint32_t LOOK_INTERVAL = 250;	// milliseconds
constexpr std::uint32_t PULSE_INTERVAL = 250;
constexpr std::uint32_t SEND_STUCK_AFTER = 2000;

void barrier()
{
	asm volatile("" : : : "memory");
}

// A BD counter moved on by one, over the page pointer at each page's end
std::uint16_t next_bd(const std::uint16_t counter)
{
	return (counter % BDS_PER_PAGE) == BDS_PER_PAGE - 2 ? counter + 2 : counter + 1;
}

// A counter from the status block: one pointing at a page pointer means the next page's first
std::uint16_t past_page_pointer(const std::uint16_t counter)
{
	return (counter % BDS_PER_PAGE) == BDS_PER_PAGE - 1 ? counter + 1 : counter;
}

// count zeroed pages from the kernel heap, page-aligned, kept for good; 0 if there is no memory
std::uintptr_t allocate_pages(const std::uint32_t count)
{
	const auto block = memory::allocate((count + 1) * PAGE_SIZE);
	if (block == 0) {
		return 0;
	}
	const auto pages = (block + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE;
	memset(reinterpret_cast<void *>(pages), 0, count * PAGE_SIZE);
	return pages;
}

std::uint32_t physical(const std::uintptr_t address)
{
	return memory::physical(address);
}

// Each page's last BD pointing at the next page, the last page's at the first
template <typename Descriptor>
void link_pages(const std::uintptr_t chain, const std::uint32_t pages)
{
	for (std::uint32_t page = 0; page < pages; ++page) {
		auto *pointer = reinterpret_cast<Descriptor *>(chain + page * PAGE_SIZE) + (BDS_PER_PAGE - 1);
		pointer->address_high = 0;
		pointer->address_low = physical(chain + (page + 1) % pages * PAGE_SIZE);
	}
}

std::uint32_t read32(const std::uintptr_t address)
{
	std::uint32_t value = 0;
	memcpy(&value, reinterpret_cast<const void *>(address), 4);
	return value;
}

std::uint16_t read16(const std::uintptr_t address)
{
	std::uint16_t value = 0;
	memcpy(&value, reinterpret_cast<const void *>(address), 2);
	return value;
}

} // namespace bce::card::detail

namespace bce::card {

Card::Card(const std::uintptr_t registers, const chip::Location location, const std::uint32_t number)
	: chip_{registers, location}, number_{number}
{
}

bool Card::allocate_memory()
{
	status_block_ = detail::allocate_pages(1);
	statistics_block_ = detail::allocate_pages(1);
	context_pages_ = detail::allocate_pages(CONTEXT_PAGES);
	receive_chain_ = detail::allocate_pages(RECEIVE_PAGES);
	receive_buffers_ = detail::allocate_pages(RECEIVE_BDS * detail::BUFFER_SIZE / detail::PAGE_SIZE);
	send_chain_ = detail::allocate_pages(SEND_PAGES);
	send_buffers_ = detail::allocate_pages(SEND_BDS * detail::BUFFER_SIZE / detail::PAGE_SIZE);
	return status_block_ != 0 && statistics_block_ != 0 && context_pages_ != 0 && receive_chain_ != 0
		&& receive_buffers_ != 0 && send_chain_ != 0 && send_buffers_ != 0;
}

bool Card::start(const firmware::Firmware &firmware, const bool has_messages)
{
	chip_.enable_window();	// before any other register is touched
	bring_up::Identity identity{};
	if (!bring_up::identify(chip_, number_, identity)) {
		return false;
	}
	if (!allocate_memory()) {
		report::say(number_, "no memory for the rings: not started");
		return false;
	}
	if (!bring_up::reset(chip_, number_)) {
		return false;
	}
	std::uint32_t context_pages[CONTEXT_PAGES];
	for (std::uint32_t i = 0; i < CONTEXT_PAGES; ++i) {
		context_pages[i] = detail::physical(context_pages_ + i * detail::PAGE_SIZE);
	}
	if (!bring_up::set_up(chip_, number_, firmware, context_pages, identity.has_management)) {
		return false;
	}
	mac_ = bring_up::mac_address(chip_);
	auto line = report::line(number_);
	line.add("MAC ");
	for (std::uint32_t i = 0; i < qos::net::MAC_SIZE; ++i) {
		report::add_byte(line, mac_.bytes[i]).add(i + 1 < qos::net::MAC_SIZE ? ":" : "");
	}
	report::say(line);
	if (mac_ == qos::net::MacAddress{} || mac_ == qos::net::BROADCAST_MAC) {
		report::say(number_, "the bootcode gave no MAC address: not started");
		return false;
	}
	if (!bring_up::start_blocks(chip_, number_, mac_, detail::physical(status_block_), detail::physical(statistics_block_),
		    identity.has_management, has_messages)) {
		return false;
	}
	hc_command_ = chip_.read(registers::HC_COMMAND);
	chip_.write(registers::MAC_RECEIVE_LIMIT, detail::RECEIVE_LIMIT);
	start_receive_filter(identity.has_management);
	if (!start_receiving() || !start_sending()) {
		return false;
	}
	start_phy();
	last_look_ = uptime::milliseconds();
	__atomic_store_n(&is_started_, true, __ATOMIC_RELEASE);
	if (has_messages) {
		enable_interrupts();
	}
	return true;
}

// Frames to our address and broadcasts (no multicast: the hash is empty),
// VLAN tags left in the frame unless management firmware wants them out
void Card::start_receive_filter(const bool has_management) const
{
	chip_.write(registers::MAC_RECEIVE_MODE,
		registers::MAC_RECEIVE_MODE_SORT | (has_management ? 0 : registers::MAC_RECEIVE_MODE_KEEP_VLAN_TAG));
	for (std::uint32_t i = 0; i < registers::MULTICAST_HASH_WORDS; ++i) {
		chip_.write(registers::MULTICAST_HASH + 4 * i, 0);
	}
	constexpr std::uint32_t SORT = registers::RECEIVE_SORT_OWN_ADDRESS | registers::RECEIVE_SORT_BROADCAST
		| registers::RECEIVE_SORT_MULTICAST_HASH;
	chip_.write(registers::RECEIVE_SORT, 0);
	chip_.write(registers::RECEIVE_SORT, SORT);
	chip_.write(registers::RECEIVE_SORT, SORT | registers::RECEIVE_SORT_ENABLE);
}

bool Card::start_receiving()
{
	detail::link_pages<detail::ReceiveDescriptor>(receive_chain_, RECEIVE_PAGES);
	receive_producer_ = 0;
	for (std::uint32_t i = 0; i < detail::RECEIVE_USABLE; ++i) {
		const auto slot = receive_producer_ % RECEIVE_BDS;
		auto &descriptor = reinterpret_cast<detail::ReceiveDescriptor *>(receive_chain_)[slot];
		descriptor.address_high = 0;
		descriptor.address_low = detail::physical(receive_buffers_ + slot * detail::BUFFER_SIZE);
		descriptor.length = detail::BUFFER_SIZE;
		descriptor.flags = detail::RECEIVE_FIRST_AND_LAST;
		receive_bytes_ += detail::BUFFER_SIZE;
		receive_producer_ = detail::next_bd(receive_producer_);
	}
	const auto mailbox = registers::MAILBOXES + (registers::RECEIVE_CONNECTION << registers::MAILBOX_SHIFT);
	chip_.write16(mailbox + registers::MAILBOX_RECEIVE_PRODUCER, receive_producer_);
	chip_.write(mailbox + registers::MAILBOX_RECEIVE_BYTES, receive_bytes_);

	// the context: an L2 BD chain, BDs read ahead, the level at which the
	// chip would ask for pause (it doesn't: no flow control)
	auto high_water = detail::RECEIVE_USABLE / 4 / registers::RECEIVE_CONTEXT_HIGH_WATER_UNIT;
	high_water = high_water > 0xF ? 0xF : high_water;
	const auto type = registers::RECEIVE_CONTEXT_TYPE_BD_CHAIN | registers::RECEIVE_CONTEXT_TYPE_SIZE
		| registers::RECEIVE_CONTEXT_PREFETCH | high_water << registers::RECEIVE_CONTEXT_HIGH_WATER_SHIFT;
	chip_.set_bits(registers::MQ_MAP_L2_5, registers::MQ_MAP_L2_5_ARM);
	const bool is_written = chip_.write_context(registers::RECEIVE_CONNECTION, registers::RECEIVE_CONTEXT_TYPE, type)
		&& chip_.write_context(registers::RECEIVE_CONNECTION, registers::RECEIVE_CONTEXT_CHAIN_HIGH, 0)
		&& chip_.write_context(registers::RECEIVE_CONNECTION, registers::RECEIVE_CONTEXT_CHAIN_LOW,
			detail::physical(receive_chain_));
	if (!is_written) {
		report::say(number_, "receive: the chip didn't take the receive context");
	}
	return is_written;
}

bool Card::start_sending()
{
	detail::link_pages<detail::SendDescriptor>(send_chain_, SEND_PAGES);
	const bool is_written = chip_.write_context(registers::SEND_CONNECTION, registers::SEND_CONTEXT_TYPE,
					registers::SEND_CONTEXT_TYPE_L2)
		&& chip_.write_context(registers::SEND_CONNECTION, registers::SEND_CONTEXT_COMMAND, registers::SEND_CONTEXT_COMMAND_L2)
		&& chip_.write_context(registers::SEND_CONNECTION, registers::SEND_CONTEXT_CHAIN_HIGH, 0)
		&& chip_.write_context(registers::SEND_CONNECTION, registers::SEND_CONTEXT_CHAIN_LOW, detail::physical(send_chain_));
	auto line = report::line(number_);
	if (!is_written) {
		report::say(line.add("send: the chip didn't take the send context"));
		return false;
	}
	report::say(line.add("rings: ").add_number(detail::RECEIVE_USABLE).add(" receive and ").add_number(detail::SEND_USABLE)
		.add(" send buffers, receiving"));
	return true;
}

void Card::start_phy()
{
	if ((chip_.read(registers::MDIO_MODE) & registers::MDIO_MODE_AUTO_POLL) != 0) {
		chip_.clear_bits(registers::MDIO_MODE, registers::MDIO_MODE_AUTO_POLL);
		chip_.read(registers::MDIO_MODE);
		report::say(number_, "PHY: the MAC was polling the PHY itself: turned off");
	}
	auto line = report::line(number_);
	const auto identifier = link::identify(chip_);
	if (!identifier) {
		report::say(line.add("PHY: no answer at MDIO address 1 (the link will stay down)"));
		return;
	}
	line.add("PHY ").add_hex(*identifier);
	report::say(line.add(link::negotiate(chip_) ? ", autonegotiating (10/100/1000)" : ", didn't take the autonegotiation"));
}

qos::net::MacAddress Card::mac_address() const
{
	return mac_;
}

bool Card::is_link_up() const
{
	return __atomic_load_n(&has_link_, __ATOMIC_ACQUIRE);
}

bool Card::is_polled() const
{
	return !__atomic_load_n(&has_interrupts_, __ATOMIC_ACQUIRE);
}

std::uint16_t Card::status_index() const
{
	detail::barrier();
	return detail::read16(status_block_ + detail::STATUS_INDEX);
}

void Card::enable_interrupts()
{
	acknowledged_index_ = status_index();
	__atomic_store_n(&has_interrupts_, true, __ATOMIC_RELEASE);
	arm_interrupt();
	chip_.write(registers::HC_COMMAND, hc_command_ | registers::HC_COMMAND_COALESCE_NOW);
}

// The next interrupt allowed: at once if the status block has moved on since the index acknowledged
void Card::arm_interrupt() const
{
	const std::uint32_t seen = registers::INTERRUPT_INDEX_VALID | acknowledged_index_;
	chip_.write(registers::INTERRUPT_ACKNOWLEDGE, seen | registers::INTERRUPT_MASKED);
	chip_.write(registers::INTERRUPT_ACKNOWLEDGE, seen);
}

void Card::on_interrupt()
{
	if (!__atomic_load_n(&is_started_, __ATOMIC_ACQUIRE)) {
		return;	// left over from before the driver: there may be no status block yet
	}
	// the index of now, not of when the next is armed: what comes in between interrupts again
	noted_index_ = status_index();
	__atomic_add_fetch(&interrupts_, 1, __ATOMIC_RELAXED);
	__atomic_store_n(&is_interrupt_noted_, true, __ATOMIC_RELEASE);
}

void Card::acknowledge_interrupt()
{
	if (!__atomic_exchange_n(&is_interrupt_noted_, false, __ATOMIC_ACQ_REL)) {
		return;
	}
	acknowledged_index_ = noted_index_;
	if (is_polled()) {
		return;	// given up on meanwhile: it stays masked
	}
	// a link change goes on interrupting until the chip hears it was seen
	const auto attention = detail::read32(status_block_ + detail::STATUS_ATTENTION) & detail::ATTENTION_LINK;
	const auto acknowledged = detail::read32(status_block_ + detail::STATUS_ATTENTION_ACKNOWLEDGED) & detail::ATTENTION_LINK;
	if (attention != acknowledged) {
		chip_.write(attention != 0 ? registers::ATTENTION_ACKNOWLEDGE_SET : registers::ATTENTION_ACKNOWLEDGE_CLEAR,
			detail::ATTENTION_LINK);
		chip_.write(registers::HC_COMMAND, hc_command_ | registers::HC_COMMAND_COALESCE_QUIETLY);
		chip_.read(registers::HC_COMMAND);
	}
	arm_interrupt();
}

// The chip is asked for one at every look (HC_COMMAND_COALESCE_NOW), so
// this notices without any traffic
void Card::watch_interrupts()
{
	if (is_polled()) {
		return;
	}
	const auto verdict = interrupt_watch_.look(__atomic_load_n(&interrupts_, __ATOMIC_RELAXED),
		status_index() != acknowledged_index_);
	if (verdict == interrupt_watch::Verdict::MISSED) {
		arm_interrupt();
	} else if (verdict == interrupt_watch::Verdict::GIVE_UP) {
		chip_.write(registers::INTERRUPT_ACKNOWLEDGE, registers::INTERRUPT_MASKED);
		__atomic_store_n(&has_interrupts_, false, __ATOMIC_RELEASE);
		report::say(number_, "its interrupts don't arrive: polled from now on");
	}
}

std::uint16_t Card::hardware_receive_consumer() const
{
	detail::barrier();
	return detail::past_page_pointer(detail::read16(status_block_ + detail::STATUS_RECEIVE_CONSUMER));
}

std::uint16_t Card::hardware_send_consumer() const
{
	detail::barrier();
	return detail::past_page_pointer(detail::read16(status_block_ + detail::STATUS_SEND_CONSUMER));
}

std::uint32_t Card::receive(const std::span<std::byte> buffer)
{
	const qos::SpinLock::Hold hold{receive_lock_};
	const auto hardware = hardware_receive_consumer();
	std::uint32_t delivered = 0;
	bool is_frame = false;
	while (!is_frame && receive_consumer_ != hardware) {
		const auto slot = receive_consumer_ % RECEIVE_BDS;
		const auto frame = receive_buffers_ + slot * detail::BUFFER_SIZE;
		const auto status = detail::read32(frame + detail::FRAME_STATUS);
		const std::uint32_t length = detail::read16(frame + detail::FRAME_LENGTH);
		const auto *data = reinterpret_cast<const std::byte *>(frame + detail::FRAME_HEADER);
		const bool has_tag = (status & detail::FRAME_HAS_VLAN_TAG) != 0;
		const std::uint32_t size = length > detail::CHECKSUM_SIZE ? length - detail::CHECKSUM_SIZE : 0;
		const std::uint32_t whole = size + (has_tag ? detail::VLAN_HEADER : 0);
		is_frame = (status & detail::FRAME_ERRORS) == 0 && size >= qos::net::HEADER_SIZE
			&& length <= detail::BUFFER_SIZE - detail::FRAME_HEADER && whole <= buffer.size();
		if (is_frame && has_tag) {
			// put back the tag the chip took out: after the two addresses
			const auto tag = detail::read16(frame + detail::FRAME_VLAN_TAG);
			const std::byte tag_header[] = {std::byte{0x81}, std::byte{0x00}, static_cast<std::byte>(tag >> 8),
				static_cast<std::byte>(tag)};
			memcpy(buffer.data(), data, 2 * qos::net::MAC_SIZE);
			memcpy(buffer.data() + 2 * qos::net::MAC_SIZE, tag_header, sizeof(tag_header));
			memcpy(buffer.data() + 2 * qos::net::MAC_SIZE + sizeof(tag_header), data + 2 * qos::net::MAC_SIZE,
				size - 2 * qos::net::MAC_SIZE);
		} else if (is_frame) {
			memcpy(buffer.data(), data, size);
		}
		delivered = is_frame ? whole : 0;

		// the buffer back to the chip: the ring is always full, so the
		// producer's BD is the one just read
		auto &descriptor = reinterpret_cast<detail::ReceiveDescriptor *>(receive_chain_)[receive_producer_ % RECEIVE_BDS];
		descriptor.address_high = 0;
		descriptor.address_low = detail::physical(receive_buffers_ + (receive_producer_ % RECEIVE_BDS) * detail::BUFFER_SIZE);
		descriptor.length = detail::BUFFER_SIZE;
		descriptor.flags = detail::RECEIVE_FIRST_AND_LAST;
		receive_producer_ = detail::next_bd(receive_producer_);
		receive_bytes_ += detail::BUFFER_SIZE;
		receive_consumer_ = detail::next_bd(receive_consumer_);
		const auto mailbox = registers::MAILBOXES + (registers::RECEIVE_CONNECTION << registers::MAILBOX_SHIFT);
		chip_.write16(mailbox + registers::MAILBOX_RECEIVE_PRODUCER, receive_producer_);
		chip_.write(mailbox + registers::MAILBOX_RECEIVE_BYTES, receive_bytes_);
	}
	if (is_frame) {
		__atomic_add_fetch(&frames_received_, 1, __ATOMIC_RELAXED);
	}
	return delivered;
}

void Card::reclaim_sent()
{
	const auto hardware = hardware_send_consumer();
	while (send_consumer_ != hardware && sends_in_flight_ != 0) {
		send_consumer_ = detail::next_bd(send_consumer_);
		--sends_in_flight_;
	}
}

bool Card::send(const std::span<const std::byte> frame)
{
	if (frame.size() < qos::net::HEADER_SIZE || frame.size() > qos::net::MAX_FRAME + detail::VLAN_HEADER) {
		return false;
	}
	const qos::SpinLock::Hold hold{send_lock_};
	reclaim_sent();
	if (sends_in_flight_ >= detail::SEND_USABLE) {
		return false;
	}
	const auto slot = send_producer_ % SEND_BDS;
	auto *buffer = reinterpret_cast<std::byte *>(send_buffers_ + slot * detail::BUFFER_SIZE);
	memcpy(buffer, frame.data(), frame.size());
	std::uint32_t size = frame.size();
	if (size < detail::MIN_FRAME) {
		memset(buffer + size, 0, detail::MIN_FRAME - size);
		size = detail::MIN_FRAME;
	}
	auto &descriptor = reinterpret_cast<detail::SendDescriptor *>(send_chain_)[slot];
	descriptor.address_high = 0;
	descriptor.address_low = detail::physical(reinterpret_cast<std::uintptr_t>(buffer));
	descriptor.length = size;
	descriptor.flags = detail::SEND_FIRST_AND_LAST;	// no checksum or VLAN offloading
	descriptor.vlan_tag = 0;
	send_producer_ = detail::next_bd(send_producer_);
	send_bytes_ += size;
	++sends_in_flight_;
	++frames_sent_;
	const auto mailbox = registers::MAILBOXES + (registers::SEND_CONNECTION << registers::MAILBOX_SHIFT);
	chip_.write16(mailbox + registers::MAILBOX_SEND_PRODUCER, send_producer_);
	chip_.write(mailbox + registers::MAILBOX_SEND_BYTES, send_bytes_);
	return true;
}

void Card::look_after()
{
	acknowledge_interrupt();
	const auto now = uptime::milliseconds();
	if (now - last_pulse_ >= detail::PULSE_INTERVAL) {
		if (chip_.pulse()) {
			last_pulse_ = now;
		} else if (++failed_pulses_ % 1000 == 0) {
			report::say(number_, "the heartbeat to the bootcode keeps finding the register window busy");
		}
	}
	if (now - last_look_ < detail::LOOK_INTERVAL) {
		return;
	}
	last_look_ = now;
	watch_interrupts();
	// the status block written now, should the chip's own timers not have
	chip_.write(registers::HC_COMMAND, hc_command_ | registers::HC_COMMAND_COALESCE_NOW);
	watch_link();
	watch_sending(now);
	watch_status_block();
}

void Card::watch_link()
{
	const auto state = link::read(chip_);
	if (!state || *state == link_) {
		return;
	}
	link_ = *state;
	auto line = report::line(number_);
	if (state->is_up) {
		link::apply(chip_, *state);
		line.add("link up, ").add_number(state->megabits).add(" Mb/s, ").add(state->is_full_duplex ? "full" : "half")
			.add(" duplex");
	} else {
		line.add("link down");
	}
	__atomic_store_n(&has_link_, state->is_up, __ATOMIC_RELEASE);
	report::say(line);
}

void Card::watch_sending(const std::uint32_t now)
{
	{
		const qos::interrupts::Off off;
		if (!send_lock_.try_lock()) {
			return;
		}
		reclaim_sent();
		const bool is_waiting = sends_in_flight_ != 0;
		const bool has_moved = send_consumer_ != watched_send_consumer_;
		const auto sent = frames_sent_;
		const auto in_flight = sends_in_flight_;
		const auto producer = send_producer_;
		const auto consumer = send_consumer_;
		send_lock_.unlock();

		if (!has_reported_first_send_ && sent != 0 && in_flight < sent) {
			has_reported_first_send_ = true;
			report::say(number_, "first frame sent");
		}
		watched_send_consumer_ = consumer;
		if (!is_waiting || has_moved) {
			send_stuck_since_ = now;
			has_reported_stuck_ = false;
			return;
		}
		if (!has_reported_stuck_ && now - send_stuck_since_ > detail::SEND_STUCK_AFTER) {
			has_reported_stuck_ = true;
			auto line = report::line(number_);
			report::say(line.add("sending stuck: producer ").add_number(producer).add(", the chip's consumer ")
				.add_number(consumer).add(", status block index ").add_number(status_index()));
		}
	}
}

void Card::watch_status_block()
{
	if (!has_reported_first_receive_ && __atomic_load_n(&frames_received_, __ATOMIC_RELAXED) != 0) {
		has_reported_first_receive_ = true;
		report::say(number_, "first frame received");
	}
	detail::barrier();
	const auto attention = detail::read32(status_block_ + detail::STATUS_ATTENTION) & ~detail::ATTENTION_LINK;
	if (attention != 0 && attention != reported_attention_) {
		reported_attention_ = attention;
		auto line = report::line(number_);
		report::say(line.add("the chip reports a block error, attention bits ").add_hex(attention));
	}
}

} // namespace bce::card
