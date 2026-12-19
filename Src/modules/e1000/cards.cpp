// The e1000 cards (cards.h): a driver for Intel's 8254x and 82574 Gigabit
// Ethernet cards (interface qos/modules/e1000.h; QEMU's e1000 and e1000e),
// implementing qos::net::NetworkDevice for each one on PCI: cards 0, 1,
// ... in the order pci lists them, each with its own rings and locks, and
// each added to the module netdev as "e1000" and its number.
//
// The card copies frames between its FIFO and memory itself (DMA), through
// two rings of 16-byte descriptors (legacy format) in memory: the receive
// ring, whose descriptors point at empty buffers the card fills, and the
// transmit ring, whose descriptors point at frames to send. Each ring has
// a head (the card's position) and a tail (ours): the card works from head
// up to tail, and marks each descriptor done (DD). Receiving and sending
// poll the descriptors: the card's interrupts stay masked.
//
// Descriptors and buffers come from the kernel heap; every buffer lies
// within one page (2048 bytes, page-aligned in pairs), so its physical
// address (memory::physical) covers it whole. The receive side and the
// transmit side each have their own lock. No offloading: legacy descriptors
// without the "insert checksum" command, RXCSUM 0; netstack checks and
// computes every IP/UDP/TCP checksum itself.
#include "cards.h"

#include "qos/spinlock.h"
#include "qos/net/network_device.h"
#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/modules/netdev.h"
#include "qos/modules/interrupts.h"
#include "qos/modules/pci.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
#include <span>
#include <string_view>

namespace e1000::cards::detail {

// The cards it drives (vendor Intel)
constexpr std::uint16_t INTEL = 0x8086;
constexpr std::uint16_t DEVICE_IDS[] = {
	0x100E,	// 82540EM (QEMU's e1000)
	0x100F,	// 82545EM
	0x10D3,	// 82574L (QEMU's e1000e)
};

// Registers (offsets in BAR0)
constexpr std::uint32_t CTRL = 0x0000;
constexpr std::uint32_t STATUS = 0x0008;
constexpr std::uint32_t ICR = 0x00C0;	// interrupt cause (reading clears it)
constexpr std::uint32_t ITR = 0x00C4;	// interrupt throttling: the least time between two, in 256 ns
constexpr std::uint32_t IMS = 0x00D0;	// interrupt mask set
constexpr std::uint32_t IMC = 0x00D8;	// interrupt mask clear
constexpr std::uint32_t RCTL = 0x0100;
constexpr std::uint32_t TCTL = 0x0400;
constexpr std::uint32_t TIPG = 0x0410;
constexpr std::uint32_t RDBAL = 0x2800;
constexpr std::uint32_t RDBAH = 0x2804;
constexpr std::uint32_t RDLEN = 0x2808;
constexpr std::uint32_t RDH = 0x2810;
constexpr std::uint32_t RDT = 0x2818;
constexpr std::uint32_t TDBAL = 0x3800;
constexpr std::uint32_t TDBAH = 0x3804;
constexpr std::uint32_t TDLEN = 0x3808;
constexpr std::uint32_t TDH = 0x3810;
constexpr std::uint32_t TDT = 0x3818;
constexpr std::uint32_t RXCSUM = 0x5000;	// receive checksum offload: off (0)
constexpr std::uint32_t MTA = 0x5200;	// multicast table, 128 words
constexpr std::uint32_t MTA_WORDS = 128;
constexpr std::uint32_t RAL = 0x5400;	// receive address 0: the MAC, loaded from the EEPROM at reset
constexpr std::uint32_t RAH = 0x5404;

// CTRL
constexpr std::uint32_t CTRL_ASDE = 1u << 5;	// detect the speed itself
constexpr std::uint32_t CTRL_SLU = 1u << 6;	// set link up
constexpr std::uint32_t CTRL_RST = 1u << 26;
// STATUS
constexpr std::uint32_t STATUS_LU = 1u << 1;
// RCTL
constexpr std::uint32_t RCTL_EN = 1u << 1;
constexpr std::uint32_t RCTL_BAM = 1u << 15;	// broadcasts too
constexpr std::uint32_t RCTL_SECRC = 1u << 26;	// strip the checksum (BSIZE 0: 2048-byte buffers)
// TCTL
constexpr std::uint32_t TCTL_EN = 1u << 1;
constexpr std::uint32_t TCTL_PSP = 1u << 3;	// pad short frames to 64 bytes
constexpr std::uint32_t TCTL_CT = 0x0F << 4;	// collision threshold
constexpr std::uint32_t TCTL_COLD = 0x40 << 12;	// collision distance (full duplex)
constexpr std::uint32_t TIPG_DEFAULT = 10 | 8 << 10 | 6 << 20;	// the manual's values for copper
// RAH
constexpr std::uint32_t RAH_VALID = 1u << 31;
// ICR, IMS: what interrupts (a frame received, the ring nearly or quite full, the link)
constexpr std::uint32_t INTERRUPT_LINK = 1u << 2;		// LSC
constexpr std::uint32_t INTERRUPT_RING_LOW = 1u << 4;		// RXDMT0
constexpr std::uint32_t INTERRUPT_OVERRUN = 1u << 6;		// RXO
constexpr std::uint32_t INTERRUPT_RECEIVED = 1u << 7;		// RXT0
constexpr std::uint32_t RECEIVE_INTERRUPTS = INTERRUPT_LINK | INTERRUPT_RING_LOW | INTERRUPT_OVERRUN | INTERRUPT_RECEIVED;
constexpr std::uint32_t THROTTLE = 390;	// 100 us: at most 10000 a second

// Descriptors (legacy format)
struct ReceiveDescriptor {
	std::uint64_t address;
	std::uint16_t length;
	std::uint16_t checksum;
	std::uint8_t status;
	std::uint8_t errors;
	std::uint16_t special;
};
struct TransmitDescriptor {
	std::uint64_t address;
	std::uint16_t length;
	std::uint8_t checksum_offset;
	std::uint8_t command;
	std::uint8_t status;
	std::uint8_t checksum_start;
	std::uint16_t special;
};
static_assert(sizeof(ReceiveDescriptor) == 16 && sizeof(TransmitDescriptor) == 16);
constexpr std::uint8_t DESCRIPTOR_DONE = 1u << 0;	// status: DD
constexpr std::uint8_t RECEIVE_END_OF_PACKET = 1u << 1;	// status: EOP
constexpr std::uint8_t SEND_END_OF_PACKET = 1u << 0;	// command: EOP
constexpr std::uint8_t SEND_INSERT_FCS = 1u << 1;	// command: IFCS, the Ethernet frame's CRC (not IP/UDP/TCP checksums)
constexpr std::uint8_t SEND_REPORT_STATUS = 1u << 3;	// command: RS (set DD when sent)

constexpr std::uint32_t DESCRIPTORS = 256;	// per ring: one page, a multiple of 128 bytes as the card wants; what comes in between two looks must fit
constexpr std::uint32_t BUFFER_SIZE = 2048;
constexpr std::uint32_t PAGE_SIZE = 4096;
constexpr std::uint32_t BUFFERS_PER_PAGE = PAGE_SIZE / BUFFER_SIZE;
constexpr std::uint32_t RESET_WAIT = 1000000;	// reads of CTRL until RST clears

// The descriptors are plain memory the card changes: the compiler must
// read them anew after this, and finish writing them before a register
// write tells the card (x86 keeps the order of the stores themselves)
void barrier()
{
	asm volatile("" : : : "memory");
}

// Pages from the kernel heap that stay: count of them, page-aligned (one
// allocation with a page to spare); 0 if there is no memory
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

class E1000 final : public qos::net::NetworkDevice {
public:
	// Reset the card at registers (its BAR0, mapped) and start receiving
	// and sending; false if there is no memory for the rings
	bool start(const std::uintptr_t registers)
	{
		registers_ = registers;
		write(IMC, 0xFFFFFFFF);
		write(CTRL, read(CTRL) | CTRL_RST);
		for (std::uint32_t i = 0; i < RESET_WAIT && (read(CTRL) & CTRL_RST) != 0; ++i) {
			asm volatile("pause");
		}
		write(IMC, 0xFFFFFFFF);	// the reset unmasked nothing, but to be sure
		read(ICR);
		write(CTRL, read(CTRL) | CTRL_SLU | CTRL_ASDE);
		for (std::uint32_t i = 0; i < MTA_WORDS; ++i) {
			write(MTA + 4 * i, 0);
		}
		write(RXCSUM, 0);	// no checksum offload: netstack checks and computes every checksum itself
		const auto low = read(RAL);
		const auto high = read(RAH);
		for (std::uint32_t i = 0; i < 4; ++i) {
			mac_.bytes[i] = static_cast<std::uint8_t>(low >> (8 * i));
		}
		mac_.bytes[4] = static_cast<std::uint8_t>(high);
		mac_.bytes[5] = static_cast<std::uint8_t>(high >> 8);
		write(RAH, high | RAH_VALID);
		return start_receiving() && start_sending();
	}

	// Its interrupt (sent as a message: pci::enable_msi) for what it receives
	void enable_interrupts()
	{
		write(ITR, THROTTLE);
		write(IMS, RECEIVE_INTERRUPTS);
		__atomic_store_n(&has_interrupts_, true, __ATOMIC_RELEASE);
	}

	bool is_polled() const override { return !__atomic_load_n(&has_interrupts_, __ATOMIC_ACQUIRE); }

	// In the interrupt: reading the cause acknowledges it (netstack reads
	// the frames in the boot processor's background work, right after)
	void acknowledge() { static_cast<void>(read(ICR)); }

	qos::net::MacAddress mac_address() const override { return mac_; }

	bool is_link_up() const override { return (read(STATUS) & STATUS_LU) != 0; }

	bool send(const std::span<const std::byte> frame) override
	{
		if (frame.size() < qos::net::HEADER_SIZE || frame.size() > qos::net::MAX_FRAME) {
			return false;
		}
		const qos::SpinLock::Hold hold{send_lock_};
		barrier();
		auto &descriptor = send_ring_[send_tail_];
		if (descriptor.command != 0 && (descriptor.status & DESCRIPTOR_DONE) == 0) {
			return false;	// the card hasn't sent what this descriptor held: the ring is full
		}
		memcpy(reinterpret_cast<void *>(send_buffers_[send_tail_]), frame.data(), frame.size());
		descriptor.address = memory::physical(send_buffers_[send_tail_]);
		descriptor.length = static_cast<std::uint16_t>(frame.size());
		descriptor.status = 0;
		descriptor.command = SEND_END_OF_PACKET | SEND_INSERT_FCS | SEND_REPORT_STATUS;	// no IC: no checksum offload
		send_tail_ = (send_tail_ + 1) % DESCRIPTORS;
		write(TDT, send_tail_);
		return true;
	}

	std::uint32_t receive(const std::span<std::byte> buffer) override
	{
		const qos::SpinLock::Hold hold{receive_lock_};
		for (;;) {
			barrier();
			auto &descriptor = receive_ring_[receive_next_];
			if ((descriptor.status & DESCRIPTOR_DONE) == 0) {
				return 0;
			}
			const std::uint32_t length = descriptor.length;
			const bool is_whole = (descriptor.status & RECEIVE_END_OF_PACKET) != 0 && descriptor.errors == 0;
			const bool fits = length <= buffer.size();
			if (is_whole && fits) {
				memcpy(buffer.data(), reinterpret_cast<const void *>(receive_buffers_[receive_next_]), length);
			}
			// the descriptor back to the card, as the new tail
			descriptor.status = 0;
			write(RDT, receive_next_);
			receive_next_ = (receive_next_ + 1) % DESCRIPTORS;
			if (is_whole && fits) {
				return length;
			}
			// a frame split over buffers (never with 2048 bytes and no jumbo
			// frames), with errors or too big: dropped, on to the next
		}
	}

private:
	std::uint32_t read(const std::uint32_t offset) const
	{
		return *reinterpret_cast<volatile std::uint32_t *>(registers_ + offset);
	}
	void write(const std::uint32_t offset, const std::uint32_t value) const
	{
		barrier();
		*reinterpret_cast<volatile std::uint32_t *>(registers_ + offset) = value;
	}

	// A ring's page and the buffers for its descriptors; false without memory
	template <typename Descriptor>
	bool make_ring(Descriptor *&ring, std::uintptr_t (&buffers)[DESCRIPTORS])
	{
		const auto pages = allocate_pages(1 + DESCRIPTORS / BUFFERS_PER_PAGE);
		if (pages == 0) {
			return false;
		}
		ring = reinterpret_cast<Descriptor *>(pages);
		for (std::uint32_t i = 0; i < DESCRIPTORS; ++i) {
			buffers[i] = pages + PAGE_SIZE + i * BUFFER_SIZE;
		}
		return true;
	}

	bool start_receiving()
	{
		if (!make_ring(receive_ring_, receive_buffers_)) {
			return false;
		}
		for (std::uint32_t i = 0; i < DESCRIPTORS; ++i) {
			receive_ring_[i].address = memory::physical(receive_buffers_[i]);
		}
		write(RDBAL, memory::physical(reinterpret_cast<std::uintptr_t>(receive_ring_)));
		write(RDBAH, 0);
		write(RDLEN, DESCRIPTORS * sizeof(ReceiveDescriptor));
		write(RDH, 0);
		write(RDT, DESCRIPTORS - 1);	// every descriptor but one the card's: head == tail means none
		write(RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC);
		return true;
	}

	bool start_sending()
	{
		if (!make_ring(send_ring_, send_buffers_)) {
			return false;
		}
		write(TDBAL, memory::physical(reinterpret_cast<std::uintptr_t>(send_ring_)));
		write(TDBAH, 0);
		write(TDLEN, DESCRIPTORS * sizeof(TransmitDescriptor));
		write(TDH, 0);
		write(TDT, 0);
		write(TIPG, TIPG_DEFAULT);
		write(TCTL, TCTL_EN | TCTL_PSP | TCTL_CT | TCTL_COLD);
		return true;
	}

	std::uintptr_t registers_ = 0;
	qos::net::MacAddress mac_{};
	bool has_interrupts_ = false;	// only atomically
	ReceiveDescriptor *receive_ring_ = nullptr;
	std::uintptr_t receive_buffers_[DESCRIPTORS]{};
	std::uint32_t receive_next_ = 0;	// the next descriptor the card fills
	qos::SpinLock receive_lock_;
	TransmitDescriptor *send_ring_ = nullptr;
	std::uintptr_t send_buffers_[DESCRIPTORS]{};
	std::uint32_t send_tail_ = 0;	// the next descriptor to fill
	qos::SpinLock send_lock_;
};

// The cards, made by init() (no global constructors in a module); the
// list doesn't change after that, so reading it needs no lock
std::vector<E1000 *> *cards;


bool is_supported(const pci::Device &device)
{
	if (device.vendor != INTEL) {
		return false;
	}
	for (const auto id : DEVICE_IDS) {
		if (device.device == id) {
			return true;
		}
	}
	return false;
}

// A card's interrupt (interrupts::attach): on the boot processor, interrupts off
void on_interrupt(const std::uintptr_t card)
{
	reinterpret_cast<E1000 *>(card)->acknowledge();
}

// Its interrupt as a message (MSI), if the card has them (QEMU's e1000e,
// not its e1000: that one is polled, netstack at every tick); whether
bool take_interrupt(E1000 &card, const std::uint32_t index)
{
	interrupts::Message message{};
	if (!interrupts::attach(on_interrupt, reinterpret_cast<std::uintptr_t>(&card), message)) {
		return false;
	}
	if (!pci::enable_msi(index, message.address, message.data)) {
		static_cast<void>(interrupts::detach(message.vector));
		return false;
	}
	card.enable_interrupts();
	return true;
}

// "e1000 card 0: 52:54:00:12:34:56 on PCI 00:03.0, link up, MSI"
void print_found(const std::uint32_t number, const pci::Device &device, const qos::net::MacAddress &mac,
	const bool is_link_up, const bool has_interrupt)
{
	constexpr char DIGITS[] = "0123456789ABCDEF";
	char line[] = "e1000 card __: __:__:__:__:__:__ on PCI __:__._";
	line[11] = DIGITS[number / 10 % 10];
	line[12] = DIGITS[number % 10];
	for (std::uint32_t i = 0; i < qos::net::MAC_SIZE; ++i) {
		line[15 + 3 * i] = DIGITS[mac.bytes[i] >> 4];
		line[16 + 3 * i] = DIGITS[mac.bytes[i] & 0xF];
	}
	line[40] = DIGITS[device.bus >> 4];
	line[41] = DIGITS[device.bus & 0xF];
	line[43] = DIGITS[device.slot >> 4];
	line[44] = DIGITS[device.slot & 0xF];
	line[46] = DIGITS[device.function];
	debug::print(std::string_view{line, sizeof(line) - 1});
	debug::print(is_link_up ? std::string_view{", link up"} : std::string_view{", no link"});
	debug::print(has_interrupt ? std::string_view{", MSI\n"} : std::string_view{", polled\n"});
}

void find_cards()
{
	cards = new std::vector<E1000 *>;
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device); ++index) {
		pci::Bar registers;
		if (!is_supported(device) || !pci::bar(index, 0, registers) || (registers.flags & pci::BAR_IO) != 0) {
			continue;
		}
		const auto mapped = memory::map_device(static_cast<std::uint32_t>(registers.address),
			static_cast<std::uint32_t>(registers.address >> 32), static_cast<std::uint32_t>(registers.size));
		if (mapped == 0) {
			continue;
		}
		// memory decoding and bus mastering on, its legacy interrupt off
		const auto command = pci::read(device.bus, device.slot, device.function, pci::COMMAND);
		pci::write(device.bus, device.slot, device.function, pci::COMMAND,
			(command & 0xFFFF) | pci::COMMAND_MEMORY | pci::COMMAND_BUS_MASTER | pci::COMMAND_NO_INTERRUPTS);
		auto *found = new E1000;
		if (!found->start(mapped)) {
			delete found;	// what its rings took stays on the heap: rare (no memory)
			continue;
		}
		const bool has_interrupt = take_interrupt(*found, index);
		print_found(cards->size(), device, found->mac_address(), found->is_link_up(), has_interrupt);
		if (!netdev::add("e1000", cards->size(), reinterpret_cast<std::uintptr_t>(static_cast<qos::net::NetworkDevice *>(found)))) {
			debug::print("e1000: a card not registered with netdev (its table is full): not usable\n");
		}
		cards->push_back(found);
	}
}

} // namespace e1000::cards::detail

namespace e1000::cards {

void find()
{
	detail::find_cards();
}

std::uint32_t count()
{
	return detail::cards->size();
}

} // namespace e1000::cards
