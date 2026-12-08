// The ring 0 module rtl8139: a crude driver for Realtek's RTL8139 Fast
// Ethernet cards (interface qos/modules/rtl8139.h; QEMU's rtl8139). Each
// card it finds on PCI is a qos::net::NetworkDevice, added to netdev as
// "rtl8139" and its number. Polled: its interrupts stay masked.
//
// Receiving: the card writes every frame into one ring buffer of 8KB (plus
// 16 bytes, plus 1500 more because of WRAP mode: a frame that runs past
// the end continues after it instead of at the start), which must be
// physically contiguous (memory::allocate_dma). Each frame starts on a
// 4-byte boundary with a 4-byte header: status (bit 0: received fine) and
// length (the checksum's 4 bytes included). The driver tells the card how
// far it has read through CAPR (the offset minus 16, the card's convention)
// and knows the ring is empty when the command register's BUFE is set.
//
// Sending: four descriptors, used in turn, each an address register (TSAD)
// and a status register (TSD): writing the size to TSD (OWN clear) starts
// it; the card sets OWN again when it has the bytes, so the buffer is free.
// Buffers of 2048 bytes on the kernel heap, each within a page. The RTL8139
// has no checksum offloading: netstack checks and computes every checksum.
#include "qos/spinlock.h"
#include "qos/net/network_device.h"
#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/modules/netdev.h"
#include "qos/modules/pci.h"
#include "qos/modules/rtl8139.h"
#include "qos/modules/uptime.h"
#include "qos/abi/module_api.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rtl8139::detail {

constexpr std::uint16_t REALTEK = 0x10EC;
constexpr std::uint16_t RTL8139 = 0x8139;

// Registers (offsets in the MMIO window)
constexpr std::uint32_t MAC0 = 0x00;		// 6 bytes
constexpr std::uint32_t MAR0 = 0x08;		// multicast hash, 8 bytes
constexpr std::uint32_t TSD0 = 0x10;		// transmit status 0-3, 32 bits each
constexpr std::uint32_t TSAD0 = 0x20;		// transmit address 0-3
constexpr std::uint32_t RBSTART = 0x30;		// receive buffer's physical address
constexpr std::uint32_t COMMAND = 0x37;		// 8 bits
constexpr std::uint32_t CAPR = 0x38;		// 16 bits: where the driver has read to, minus 16
constexpr std::uint32_t INTERRUPT_MASK = 0x3C;	// 16 bits
constexpr std::uint32_t INTERRUPT_STATUS = 0x3E;	// 16 bits
constexpr std::uint32_t TX_CONFIG = 0x40;
constexpr std::uint32_t RX_CONFIG = 0x44;
constexpr std::uint32_t CONFIG1 = 0x52;		// 8 bits
constexpr std::uint32_t MEDIA_STATUS = 0x58;	// 8 bits

constexpr std::uint8_t COMMAND_RESET = 1u << 4;
constexpr std::uint8_t COMMAND_RX_ENABLE = 1u << 3;
constexpr std::uint8_t COMMAND_TX_ENABLE = 1u << 2;
constexpr std::uint8_t COMMAND_BUFFER_EMPTY = 1u << 0;
constexpr std::uint8_t MEDIA_LINK_FAIL = 1u << 2;	// LINKB: set without a link

// RX config: own MAC (1), broadcast (3), WRAP (7), DMA burst unlimited
// (bits 8-10), ring 8K + 16 (bits 11-12: 0), no FIFO threshold (bits 13-15)
constexpr std::uint32_t RX_ACCEPT_MINE = 1u << 1;
constexpr std::uint32_t RX_ACCEPT_BROADCAST = 1u << 3;
constexpr std::uint32_t RX_WRAP = 1u << 7;
constexpr std::uint32_t RX_DMA_UNLIMITED = 7u << 8;
constexpr std::uint32_t RX_FIFO_NONE = 7u << 13;
// TX config: DMA burst 2048 (bits 8-10), standard inter-frame gap (24-25)
constexpr std::uint32_t TX_DMA_2048 = 7u << 8;
constexpr std::uint32_t TX_GAP = 3u << 24;

// TSD
constexpr std::uint32_t TSD_OWN = 1u << 13;	// the card has the bytes: the buffer is free
constexpr std::uint32_t TSD_SIZE = 0x1FFF;
// The receive header's status
constexpr std::uint16_t RX_OK = 1u << 0;

constexpr std::uint32_t RING_SIZE = 8192;
constexpr std::uint32_t RING_SLACK = 16 + 1500;	// the card's 16, and WRAP's room for a frame past the end
constexpr std::uint32_t HEADER_SIZE = 4;	// status, length
constexpr std::uint32_t FCS_SIZE = 4;
constexpr std::uint32_t CAPR_BIAS = 16;
constexpr std::uint32_t MAX_RECEIVED = qos::net::MAX_FRAME + FCS_SIZE;

constexpr std::uint32_t DESCRIPTORS = 4;
constexpr std::uint32_t BUFFER_SIZE = 2048;
constexpr std::uint32_t PAGE_SIZE = 4096;
constexpr std::uint32_t MIN_FRAME = 60;
constexpr std::uint32_t RESET_TIMEOUT = 20;	// milliseconds

void barrier()
{
	asm volatile("" : : : "memory");
}

class Card final : public qos::net::NetworkDevice {
public:
	explicit Card(const std::uintptr_t registers) : registers_{registers} {}

	// Power on, reset and start the card; false if it doesn't come out of
	// reset or there is no memory
	bool start()
	{
		write8(CONFIG1, 0);	// out of power-down
		write8(COMMAND, COMMAND_RESET);
		const auto start = uptime::milliseconds();
		while ((read8(COMMAND) & COMMAND_RESET) != 0) {
			if (uptime::milliseconds() - start > RESET_TIMEOUT) {
				return false;
			}
			asm volatile("pause");
		}
		for (std::uint32_t i = 0; i < qos::net::MAC_SIZE; ++i) {
			mac_.bytes[i] = read8(MAC0 + i);
		}
		ring_ = memory::allocate_dma(RING_SIZE + RING_SLACK);
		const auto buffers = memory::allocate(DESCRIPTORS * BUFFER_SIZE + PAGE_SIZE);
		if (ring_ == 0 || buffers == 0) {
			return false;
		}
		const auto aligned = (buffers + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE;	// two buffers a page
		for (std::uint32_t i = 0; i < DESCRIPTORS; ++i) {
			send_buffers_[i] = aligned + i * BUFFER_SIZE;
		}
		write16(INTERRUPT_MASK, 0);	// polled
		write16(INTERRUPT_STATUS, 0xFFFF);
		write32(RBSTART, memory::physical(ring_));
		write32(MAR0, 0);	// no multicast
		write32(MAR0 + 4, 0);
		write8(COMMAND, COMMAND_RX_ENABLE | COMMAND_TX_ENABLE);
		write32(RX_CONFIG, RX_ACCEPT_MINE | RX_ACCEPT_BROADCAST | RX_WRAP | RX_DMA_UNLIMITED | RX_FIFO_NONE);
		write32(TX_CONFIG, TX_DMA_2048 | TX_GAP);
		write16(CAPR, static_cast<std::uint16_t>(0 - CAPR_BIAS));
		return true;
	}

	qos::net::MacAddress mac_address() const override { return mac_; }

	bool is_link_up() const override { return (read8(MEDIA_STATUS) & MEDIA_LINK_FAIL) == 0; }

	bool send(const std::span<const std::byte> frame) override
	{
		if (frame.size() < qos::net::HEADER_SIZE || frame.size() > qos::net::MAX_FRAME) {
			return false;
		}
		const qos::SpinLock::Hold hold{send_lock_};
		const auto status_register = TSD0 + 4 * send_next_;
		if ((read32(status_register) & TSD_OWN) == 0) {
			return false;	// the card hasn't taken this one's bytes yet: all four are busy
		}
		auto *buffer = reinterpret_cast<std::byte *>(send_buffers_[send_next_]);
		memcpy(buffer, frame.data(), frame.size());
		std::uint32_t size = frame.size();
		if (size < MIN_FRAME) {
			memset(buffer + size, 0, MIN_FRAME - size);
			size = MIN_FRAME;
		}
		write32(TSAD0 + 4 * send_next_, memory::physical(send_buffers_[send_next_]));
		write32(status_register, size & TSD_SIZE);	// OWN clear: send
		send_next_ = (send_next_ + 1) % DESCRIPTORS;
		return true;
	}

	std::uint32_t receive(const std::span<std::byte> buffer) override
	{
		const qos::SpinLock::Hold hold{receive_lock_};
		while ((read8(COMMAND) & COMMAND_BUFFER_EMPTY) == 0) {
			barrier();
			const auto *packet = reinterpret_cast<const std::byte *>(ring_ + receive_offset_);
			std::uint16_t status;
			std::uint16_t length;
			memcpy(&status, packet, sizeof(status));
			memcpy(&length, packet + 2, sizeof(length));
			if ((status & RX_OK) == 0 || length < FCS_SIZE || length > MAX_RECEIVED) {
				resynchronise();	// a broken header: skip to where the card writes
				return 0;
			}
			const std::uint32_t size = length - FCS_SIZE;
			const bool fits = size <= buffer.size();
			if (fits) {
				memcpy(buffer.data(), packet + HEADER_SIZE, size);	// WRAP: never split at the end
			}
			receive_offset_ = ((receive_offset_ + HEADER_SIZE + length + 3) & ~3u) % RING_SIZE;
			write16(CAPR, static_cast<std::uint16_t>(receive_offset_ - CAPR_BIAS));
			if (fits) {
				return size;
			}
		}
		return 0;
	}

private:
	std::uint8_t read8(const std::uint32_t offset) const
	{
		return *reinterpret_cast<volatile std::uint8_t *>(registers_ + offset);
	}
	std::uint16_t read16(const std::uint32_t offset) const
	{
		return *reinterpret_cast<volatile std::uint16_t *>(registers_ + offset);
	}
	std::uint32_t read32(const std::uint32_t offset) const
	{
		return *reinterpret_cast<volatile std::uint32_t *>(registers_ + offset);
	}
	void write8(const std::uint32_t offset, const std::uint8_t value) const
	{
		barrier();
		*reinterpret_cast<volatile std::uint8_t *>(registers_ + offset) = value;
	}
	void write16(const std::uint32_t offset, const std::uint16_t value) const
	{
		barrier();
		*reinterpret_cast<volatile std::uint16_t *>(registers_ + offset) = value;
	}
	void write32(const std::uint32_t offset, const std::uint32_t value) const
	{
		barrier();
		*reinterpret_cast<volatile std::uint32_t *>(registers_ + offset) = value;
	}

	// Drop everything the ring holds: read up to where the card writes
	// (CBR, 0x3A)
	void resynchronise()
	{
		constexpr std::uint32_t CBR = 0x3A;
		receive_offset_ = read16(CBR) % RING_SIZE;
		write16(CAPR, static_cast<std::uint16_t>(receive_offset_ - CAPR_BIAS));
	}

	std::uintptr_t registers_;
	qos::net::MacAddress mac_{};
	std::uintptr_t ring_ = 0;
	std::uint32_t receive_offset_ = 0;
	qos::SpinLock receive_lock_;
	std::uintptr_t send_buffers_[DESCRIPTORS]{};
	std::uint32_t send_next_ = 0;
	qos::SpinLock send_lock_;
};

// The cards, made by init() (no global constructors in a module); the
// list doesn't change after that
std::vector<Card *> *cards;

std::optional<pci::Bar> registers_of(const std::uint32_t index)
{
	pci::Bar bar;
	for (std::uint32_t number = 0; number < pci::BARS; ++number) {
		if (pci::bar(index, number, bar) && (bar.flags & pci::BAR_IO) == 0) {
			return bar;
		}
	}
	return std::nullopt;
}

void append_hex(std::string &text, const std::uint32_t value, const std::uint32_t digits)
{
	constexpr char DIGITS[] = "0123456789ABCDEF";
	for (std::uint32_t i = digits; i-- > 0;) {
		text += DIGITS[(value >> (4 * i)) & 0xF];
	}
}

// "rtl8139 card 0: 52:54:00:12:34:56 on PCI 00:04.0, link up"
void print_found(const std::uint32_t number, const pci::Device &device, const Card &card)
{
	std::string line = "rtl8139 card ";
	line += static_cast<char>('0' + number % 10);
	line += ": ";
	const auto mac = card.mac_address();
	for (std::uint32_t i = 0; i < qos::net::MAC_SIZE; ++i) {
		if (i != 0) {
			line += ':';
		}
		append_hex(line, mac.bytes[i], 2);
	}
	line += " on PCI ";
	append_hex(line, device.bus, 2);
	line += ':';
	append_hex(line, device.slot, 2);
	line += '.';
	append_hex(line, device.function, 1);
	line += card.is_link_up() ? ", link up\n" : ", no link\n";
	debug::print(line);
}

std::uint32_t init(const qos::module_api::Environment &)
{
	cards = new std::vector<Card *>;
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device); ++index) {
		if (device.vendor != REALTEK || device.device != RTL8139) {
			continue;
		}
		const auto bar = registers_of(index);
		if (!bar) {
			continue;
		}
		const auto mapped = memory::map_device(static_cast<std::uint32_t>(bar->address),
			static_cast<std::uint32_t>(bar->address >> 32), static_cast<std::uint32_t>(bar->size));
		if (mapped == 0) {
			continue;
		}
		// memory decoding and bus mastering on, its legacy interrupt off
		const auto command = pci::read(device.bus, device.slot, device.function, pci::COMMAND);
		pci::write(device.bus, device.slot, device.function, pci::COMMAND,
			(command & 0xFFFF) | pci::COMMAND_MEMORY | pci::COMMAND_BUS_MASTER | pci::COMMAND_NO_INTERRUPTS);
		auto *card = new Card{mapped};
		if (!card->start()) {
			debug::print("rtl8139: the card didn't start\n");
			delete card;	// what it took stays allocated
			continue;
		}
		print_found(cards->size(), device, *card);
		if (!netdev::add("rtl8139", cards->size(), reinterpret_cast<std::uintptr_t>(static_cast<qos::net::NetworkDevice *>(card)))) {
			debug::print("rtl8139: a card not registered with netdev (its table is full): not usable\n");
		}
		cards->push_back(card);
	}
	return 0;	// no card is fine too: count() is 0
}

} // namespace rtl8139::detail

std::uint32_t rtl8139::count()
{
	return detail::cards->size();
}

namespace rtl8139::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<rtl8139::count>("count"),
};

} // namespace rtl8139::detail

QOS_MODULE("rtl8139", rtl8139::detail::EXPORTS, rtl8139::detail::init);
