// The r8169 cards (cards.h): a minimal driver for Realtek's RTL8168/8111 and
// RTL8169 Gigabit Ethernet cards (interface qos/modules/r8169.h), after
// Docs/references/R8169_DRIVER_MAP.md (how Linux's r8169 drives them;
// section numbers below are that document's). Each card it finds on PCI is
// a qos::net::NetworkDevice, added to netdev as "r8169" and its number.
//
// Minimal: the chip is identified by its XID (§3), the 8168G and newer get
// their pre-init (§7.1 step 8), the chip is reset and started with the
// essential registers of §7.3 (rings, RX/TX config, the RX gate). Left out:
// ASPM and CLKREQ, the per-chip EPHY tables, EEE, jumbo frames, offloads,
// DASH and all PHY work (its interrupt is a message, MSI, for what it
// receives; the stack reads the ring itself): the PHY is left as
// the firmware left it (autonegotiating), without the vendor patch some
// chips want (§11), so on those the link may not come up.
//
// The data path (§6): rings of 16-byte descriptors (two option words and a
// 64-bit address); "owned by NIC" set last, after a barrier; the doorbell
// (0x38 bit 6) rung on every send. Buffers of 2048 bytes on the kernel heap,
// each within a page (memory::physical). Receive and send each have their
// own lock.
#include "cards.h"

#include "qos/abi/hardware.h"
#include "qos/spinlock.h"
#include "qos/net/network_device.h"
#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/modules/netdev.h"
#include "qos/modules/interrupts.h"
#include "qos/modules/pci.h"
#include "qos/modules/uptime.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace r8169::cards::detail {

// §3.1: the Realtek IDs (the rebadged ones are left out)
constexpr std::uint16_t REALTEK = 0x10EC;
QOS_HARDWARE(DRIVEN) = {
	qos::hardware::pci_devices("Realtek RTL8111/8168 Ethernet", REALTEK, 0x8161, 0x8161),
	qos::hardware::pci_devices("Realtek RTL8169/8110 Ethernet", REALTEK, 0x8167, 0x8167),
	qos::hardware::pci_devices("Realtek RTL8111/8168 Ethernet", REALTEK, 0x8168, 0x8168),
	qos::hardware::pci_devices("Realtek RTL8169 Ethernet", REALTEK, 0x8169, 0x8169),
};

// §4.1 / §4.2: registers (offsets in the MMIO window)
constexpr std::uint32_t MAC0 = 0x00;		// station address, 6 bytes
constexpr std::uint32_t MAR0 = 0x08;		// multicast hash, 8 bytes
constexpr std::uint32_t TX_RING_LOW = 0x20;
constexpr std::uint32_t TX_RING_HIGH = 0x24;
constexpr std::uint32_t CHIP_COMMAND = 0x37;	// 8 bits
constexpr std::uint32_t TX_POLL = 0x38;		// 8 bits: the doorbell
constexpr std::uint32_t INTERRUPT_MASK = 0x3C;	// 16 bits
constexpr std::uint32_t INTERRUPT_STATUS = 0x3E;	// 16 bits, cleared by writing the bits back
constexpr std::uint16_t RX_OVERRUN = 1u << 4 | 1u << 6;	// §4.4: no free descriptor, the FIFO full
// What interrupts (the mask): a frame received, a receive error, the link.
// Not the overrun bits: they stay set until the restart (recover_from_overrun
// looks at them), and a bit that stays set lets no further message out.
constexpr std::uint16_t RECEIVE_EVENTS = 1u << 0 | 1u << 1 | 1u << 5;
constexpr std::uint32_t TX_CONFIG = 0x40;
constexpr std::uint32_t RX_CONFIG = 0x44;
constexpr std::uint32_t CONFIG_LOCK = 0x50;	// 8 bits
constexpr std::uint32_t PHY_STATUS = 0x6C;	// 8 bits
constexpr std::uint32_t MAC_OCP = 0xB0;		// 8168G and newer
constexpr std::uint32_t MCU = 0xD3;		// 8 bits, 8168
constexpr std::uint32_t RX_MAX_SIZE = 0xDA;	// 16 bits
constexpr std::uint32_t C_PLUS_COMMAND = 0xE0;	// 16 bits
constexpr std::uint32_t INTERRUPT_MITIGATION = 0xE2;	// 16 bits
constexpr std::uint32_t RX_RING_LOW = 0xE4;
constexpr std::uint32_t RX_RING_HIGH = 0xE8;
constexpr std::uint32_t MAX_TX_PACKET = 0xEC;	// 8 bits
constexpr std::uint32_t MISC = 0xF0;		// 32 bits, 8168E and newer

// Bits
constexpr std::uint8_t COMMAND_RESET = 1u << 4;
constexpr std::uint8_t COMMAND_RX_ENABLE = 1u << 3;
constexpr std::uint8_t COMMAND_TX_ENABLE = 1u << 2;
constexpr std::uint8_t POLL_NORMAL_PRIORITY = 1u << 6;
constexpr std::uint8_t CONFIG_UNLOCK = 0xC0;
constexpr std::uint8_t CONFIG_LOCKED = 0x00;
constexpr std::uint8_t PHY_LINK = 1u << 1;
constexpr std::uint8_t MCU_NOW_IS_OOB = 1u << 7;

// The ERI window (8168E-VL and newer): extended registers, 32 bits at an
// address, written through ERI_DATA and ERI_COMMAND (flag, byte mask,
// address); the flag clears when a write is done, sets when a read is
constexpr std::uint32_t ERI_DATA = 0x70;	// 32 bits
constexpr std::uint32_t ERI_COMMAND = 0x74;	// 32 bits
constexpr std::uint32_t ERI_FLAG = 1u << 31;	// write: start; done when clear. Read: done when set
constexpr std::uint32_t ERI_MASK_ALL = 0xFu << 12;	// all four bytes
constexpr std::uint32_t ERI_MASK_LOW = 0x3u << 12;	// the low two
constexpr std::uint32_t ERI_TIMEOUT = 10;	// milliseconds (Linux: 100 x 100 us)
constexpr std::uint8_t MCU_LINK_LIST_READY = 1u << 1;
constexpr std::uint32_t MISC_RX_GATE = 1u << 19;
// RX checksum offload and VLAN stripping: off. Sending never sets a
// descriptor's checksum bits (options1 bits 16-18 in the v1 format,
// options2 bits 28-31 in v2): netstack checks and computes every IP/UDP/TCP
// checksum itself, so no offloading until there is a plan for it.
constexpr std::uint16_t C_PLUS_OFFLOADS = (1u << 5) | (1u << 6);
constexpr std::uint32_t OCP_FLAG = 1u << 31;
constexpr std::uint32_t OCP_E8DE = 0xE8DE;

// RX config (§4.1): accept own MAC (1) and broadcast (3); burst 7 (bits 8-10)
constexpr std::uint32_t RX_ACCEPT_MINE = 1u << 1;
constexpr std::uint32_t RX_ACCEPT_BROADCAST = 1u << 3;
constexpr std::uint32_t RX_DMA_BURST = 7u << 8;
constexpr std::uint32_t RX_EARLY_OFF = 1u << 11;
constexpr std::uint32_t RX_FIFO_NONE = 7u << 13;	// 8169: no threshold
constexpr std::uint32_t RX_MULTI_ENABLE = 1u << 14;
constexpr std::uint32_t RX_128_INT_ENABLE = 1u << 15;
// TX config: burst 7 (bits 8-10), shortest inter-frame gap 3 (bits 24-25),
// auto FIFO (bit 7, 8168E-VL and newer)
constexpr std::uint32_t TX_DMA_BURST = 7u << 8;
constexpr std::uint32_t TX_GAP = 3u << 24;
constexpr std::uint32_t TX_AUTO_FIFO = 1u << 7;

// §6.1: descriptors
struct Descriptor {
	std::uint32_t options1;
	std::uint32_t options2;
	std::uint64_t address;
};
static_assert(sizeof(Descriptor) == 16);
constexpr std::uint32_t OWNED_BY_NIC = 1u << 31;
constexpr std::uint32_t END_OF_RING = 1u << 30;
constexpr std::uint32_t FIRST_FRAGMENT = 1u << 29;
constexpr std::uint32_t LAST_FRAGMENT = 1u << 28;
constexpr std::uint32_t RX_ERROR_SUMMARY = 1u << 21;
constexpr std::uint32_t RX_LENGTH = 0x3FFF;
constexpr std::uint32_t FCS_SIZE = 4;	// the chip leaves the checksum on received frames

// Per ring (the chip wraps at END_OF_RING). What arrives between two looks
// must fit: a program on a shared core may be busy for tens of milliseconds,
// in which a TCP sender can send a whole receive window (1MB)
constexpr std::uint32_t RECEIVE_DESCRIPTORS = 1024;	// the most the chip takes
constexpr std::uint32_t SEND_DESCRIPTORS = 256;
constexpr std::uint32_t BUFFER_SIZE = 2048;
constexpr std::uint32_t PAGE_SIZE = 4096;
constexpr std::uint32_t BUFFERS_PER_PAGE = PAGE_SIZE / BUFFER_SIZE;
constexpr std::uint32_t MIN_FRAME = 60;	// padded up to this (§6.3 step 3)

constexpr std::uint32_t RESET_TIMEOUT = 20;	// milliseconds (§6.6: 100 x 100 µs)
constexpr std::uint32_t FIFO_TIMEOUT = 20;	// milliseconds (§7.1: 42 x 100 µs in Linux)

// §3.3: the chips, by XID (bits 31-20 of TX config, masked with 0xFCF)
enum class Family : std::uint8_t {
	RTL8169,	// generations 02-06: conventional PCI
	RTL8168_OLD,	// 8168B to 8168D/DP: before E-VL
	RTL8168_EVL,	// 8168E-VL and 8168F: E-VL and newer, before G
	RTL8168_G,	// 8168G and newer: MAC-OCP, RX gate, OOB
};

struct Chip {
	std::uint32_t mask;
	std::uint32_t value;
	std::string_view name;
	Family family;
};

// First match wins, as in Linux's table
constexpr Chip CHIPS[] = {
	{0x7CF, 0x54B, "RTL8168FP", Family::RTL8168_G},
	{0x7CF, 0x502, "RTL8168EP", Family::RTL8168_G},
	{0x7CF, 0x541, "RTL8168H", Family::RTL8168_G},
	{0x7CF, 0x6C0, "RTL8168M", Family::RTL8168_G},
	{0x7CF, 0x509, "RTL8168GU", Family::RTL8168_G},
	{0x7CF, 0x4C0, "RTL8168G", Family::RTL8168_G},
	{0x7CF, 0x481, "RTL8168F", Family::RTL8168_EVL},
	{0x7CF, 0x480, "RTL8168F", Family::RTL8168_EVL},
	{0x7C8, 0x2C8, "RTL8168E-VL", Family::RTL8168_EVL},
	{0x7CF, 0x2C1, "RTL8168E", Family::RTL8168_OLD},
	{0x7C8, 0x2C0, "RTL8168E", Family::RTL8168_OLD},
	{0x7CF, 0x281, "RTL8168D", Family::RTL8168_OLD},
	{0x7C8, 0x280, "RTL8168D", Family::RTL8168_OLD},
	{0x7CF, 0x28A, "RTL8168DP", Family::RTL8168_OLD},
	{0x7CF, 0x28B, "RTL8168DP", Family::RTL8168_OLD},
	{0x7C8, 0x3C0, "RTL8168C", Family::RTL8168_OLD},
	{0x7C8, 0x380, "RTL8168B", Family::RTL8168_OLD},
	{0xFC8, 0x980, "RTL8169SC", Family::RTL8169},
	{0xFC8, 0x180, "RTL8169SB", Family::RTL8169},
	{0xFC8, 0x100, "RTL8110S", Family::RTL8169},
	{0xFC8, 0x040, "RTL8169S", Family::RTL8169},
	{0xFC8, 0x008, "RTL8169", Family::RTL8169},
};
constexpr std::uint32_t XID_MASK = 0xFCF;

const Chip *chip_of(const std::uint32_t xid)
{
	for (const auto &chip : CHIPS) {
		if ((xid & chip.mask) == chip.value) {
			return &chip;
		}
	}
	return nullptr;
}

// The descriptors are plain memory the card changes: the compiler must
// read them anew after this, and finish writing them before a register
// write tells the card (x86 keeps the order of the stores themselves)
void barrier()
{
	asm volatile("" : : : "memory");
}

// Pages from the kernel heap that stay: count of them, page-aligned (the
// rings want 256 bytes), zeroed; 0 if there is no memory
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

class Card final : public qos::net::NetworkDevice {
public:
	Card(const std::uintptr_t registers, const Chip &chip) : registers_{registers}, chip_{chip} {}

	// Reset and start the chip; false if it doesn't come out of reset or
	// there is no memory for the rings
	bool start()
	{
		write16(INTERRUPT_MASK, 0);	// polled
		write16(INTERRUPT_STATUS, 0xFFFF);
		if (chip_.family == Family::RTL8168_G && !prepare_8168g()) {
			return false;
		}
		if (!reset()) {
			return false;
		}
		for (std::uint32_t i = 0; i < qos::net::MAC_SIZE; ++i) {
			mac_.bytes[i] = read8(MAC0 + i);
		}
		if (!make_ring(receive_ring_, receive_buffers_) || !make_ring(send_ring_, send_buffers_)) {
			return false;
		}
		start_rings();
		return true;
	}

	qos::net::MacAddress mac_address() const override { return mac_; }

	bool is_link_up() const override { return (read8(PHY_STATUS) & PHY_LINK) != 0; }

	bool is_polled() const override { return !__atomic_load_n(&has_interrupts_, __ATOMIC_ACQUIRE); }

	// Its interrupt (sent as a message: pci::enable_msi) for what it receives
	void enable_interrupts()
	{
		__atomic_store_n(&has_interrupts_, true, __ATOMIC_RELEASE);
		write16(INTERRUPT_MASK, RECEIVE_EVENTS);
	}

	// In the interrupt: its events written back acknowledge them (netstack
	// reads the frames in the boot processor's background work, right after)
	void acknowledge() const
	{
		if (const auto events = static_cast<std::uint16_t>(read16(INTERRUPT_STATUS) & RECEIVE_EVENTS); events != 0) {
			write16(INTERRUPT_STATUS, events);
		}
	}

	bool send(const std::span<const std::byte> frame) override
	{
		if (frame.size() < qos::net::HEADER_SIZE || frame.size() > qos::net::MAX_FRAME) {
			return false;
		}
		const qos::SpinLock::Hold hold{send_lock_};
		barrier();
		auto &descriptor = send_ring_[send_next_];
		if ((descriptor.options1 & OWNED_BY_NIC) != 0) {
			write8(TX_POLL, POLL_NORMAL_PRIORITY);	// still sending: kick again (it loses doorbells, §6.3)
			return false;
		}
		auto *buffer = reinterpret_cast<std::byte *>(send_buffers_[send_next_]);
		memcpy(buffer, frame.data(), frame.size());
		std::uint32_t size = frame.size();
		if (size < MIN_FRAME) {
			memset(buffer + size, 0, MIN_FRAME - size);
			size = MIN_FRAME;
		}
		descriptor.address = memory::physical(send_buffers_[send_next_]);
		descriptor.options2 = 0;
		barrier();	// the rest first: the card takes the descriptor once it owns it
		descriptor.options1 = OWNED_BY_NIC | (send_next_ == SEND_DESCRIPTORS - 1 ? END_OF_RING : 0) | FIRST_FRAGMENT
			| LAST_FRAGMENT | size;
		send_next_ = (send_next_ + 1) % SEND_DESCRIPTORS;
		write8(TX_POLL, POLL_NORMAL_PRIORITY);
		return true;
	}

	std::uint32_t receive(const std::span<std::byte> buffer) override
	{
		const qos::SpinLock::Hold hold{receive_lock_};
		for (;;) {
			barrier();
			auto status = receive_ring_[receive_next_].options1;
			if ((status & OWNED_BY_NIC) != 0 && __atomic_load_n(&has_interrupts_, __ATOMIC_ACQUIRE)) {
				// empty: its events acknowledged here too (one left set lets no
				// further message out: a lost one would stop them for good),
				// then a look again for a frame that came in between
				acknowledge();
				barrier();
				status = receive_ring_[receive_next_].options1;
			}
			if ((status & OWNED_BY_NIC) != 0) {
				recover_from_overrun();
				return 0;
			}
			const std::uint32_t length = status & RX_LENGTH;
			const bool is_whole = (status & FIRST_FRAGMENT) != 0 && (status & LAST_FRAGMENT) != 0
				&& (status & RX_ERROR_SUMMARY) == 0 && length > FCS_SIZE;
			const std::uint32_t size = is_whole ? length - FCS_SIZE : 0;
			const bool fits = is_whole && size <= buffer.size();
			if (fits) {
				memcpy(buffer.data(), reinterpret_cast<const void *>(receive_buffers_[receive_next_]), size);
			}
			give_to_card(receive_next_);
			receive_next_ = (receive_next_ + 1) % RECEIVE_DESCRIPTORS;
			if (fits) {
				return size;
			}
			// split over buffers, with errors or too big: dropped, on to the next
		}
	}

	const Chip &chip() const { return chip_; }

private:
	std::uint8_t read8(const std::uint32_t offset) const
	{
		return *reinterpret_cast<volatile std::uint8_t *>(registers_ + offset);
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
	std::uint16_t read16(const std::uint32_t offset) const
	{
		return *reinterpret_cast<volatile std::uint16_t *>(registers_ + offset);
	}
	void write32(const std::uint32_t offset, const std::uint32_t value) const
	{
		barrier();
		*reinterpret_cast<volatile std::uint32_t *>(registers_ + offset) = value;
	}

	// §5 path 3: MAC-OCP registers (8168G and newer), through 0xB0
	std::uint16_t read_mac_ocp(const std::uint32_t reg) const
	{
		write32(MAC_OCP, reg << 15);
		return static_cast<std::uint16_t>(read32(MAC_OCP));
	}
	void write_mac_ocp(const std::uint32_t reg, const std::uint16_t value) const
	{
		write32(MAC_OCP, OCP_FLAG | reg << 15 | value);
	}

	// Wait until the MCU register has bit set; false on timeout
	bool wait_mcu(const std::uint8_t bit, const std::uint32_t timeout) const
	{
		const auto start = uptime::milliseconds();
		while ((read8(MCU) & bit) == 0) {
			if (uptime::milliseconds() - start > timeout) {
				return false;
			}
			asm volatile("pause");
		}
		return true;
	}

	void wait_milliseconds(const std::uint32_t milliseconds) const
	{
		const auto start = uptime::milliseconds();
		while (uptime::milliseconds() - start <= milliseconds) {
			asm volatile("pause");
		}
	}

	// §7.1 step 8: close the RX gate, stop TX and RX, leave OOB mode, and the
	// two FIFO handshakes in MAC-OCP 0xE8DE (bit 14 cleared, bit 15 set,
	// each waiting for "link-list FIFO ready")
	bool prepare_8168g() const
	{
		write32(MISC, read32(MISC) | MISC_RX_GATE);
		write8(CHIP_COMMAND, read8(CHIP_COMMAND) & ~(COMMAND_TX_ENABLE | COMMAND_RX_ENABLE));
		wait_milliseconds(1);
		write8(MCU, read8(MCU) & ~MCU_NOW_IS_OOB);
		write_mac_ocp(OCP_E8DE, read_mac_ocp(OCP_E8DE) & ~(1u << 14));
		if (!wait_mcu(MCU_LINK_LIST_READY, FIFO_TIMEOUT)) {
			return false;
		}
		write_mac_ocp(OCP_E8DE, read_mac_ocp(OCP_E8DE) | (1u << 15));
		return wait_mcu(MCU_LINK_LIST_READY, FIFO_TIMEOUT);
	}

	// ERI register addr: write value (the bytes mask says), read it
	bool eri_write(const std::uint32_t address, const std::uint32_t mask, const std::uint32_t value) const
	{
		write32(ERI_DATA, value);
		write32(ERI_COMMAND, ERI_FLAG | mask | address);
		const auto start = uptime::milliseconds();
		while ((read32(ERI_COMMAND) & ERI_FLAG) != 0) {
			if (uptime::milliseconds() - start > ERI_TIMEOUT) {
				return false;
			}
			asm volatile("pause");
		}
		return true;
	}

	std::uint32_t eri_read(const std::uint32_t address) const
	{
		write32(ERI_COMMAND, ERI_MASK_ALL | address);
		const auto start = uptime::milliseconds();
		while ((read32(ERI_COMMAND) & ERI_FLAG) == 0) {
			if (uptime::milliseconds() - start > ERI_TIMEOUT) {
				return 0xFFFFFFFF;
			}
			asm volatile("pause");
		}
		return read32(ERI_DATA);
	}

	void eri_modify(const std::uint32_t address, const std::uint32_t set, const std::uint32_t clear) const
	{
		eri_write(address, ERI_MASK_ALL, (eri_read(address) & ~clear) | set);
	}

	// The 8168E-VL's own start (Linux's rtl_hw_start_8168e_2, the part that
	// concerns receiving and sending; not its EPHY table, EEE or power
	// saving): FIFO sizes and thresholds, the packet filter reset, and out
	// of OOB mode (the firmware may leave the chip to its management side,
	// for wake-on-LAN)
	void start_8168evl() const
	{
		eri_write(0xC0, ERI_MASK_LOW, 0x0000);
		eri_write(0xB8, ERI_MASK_ALL, 0x0000);
		eri_write(0xC8, ERI_MASK_ALL, 0x00100002);	// RX FIFO: static 0x10, dynamic 0x02
		eri_write(0xE8, ERI_MASK_ALL, 0x00100006);	// TX FIFO: static 0x10, dynamic 0x06
		eri_modify(0x1D0, 1u << 1, 0);
		eri_modify(0xDC, 0, 1u << 0);	// the packet filter reset: off, then on
		eri_modify(0xDC, 1u << 0, 0);
		eri_modify(0x1B0, 1u << 4, 0);
		eri_write(0xCC, ERI_MASK_ALL, 0x00000050);
		eri_write(0xD0, ERI_MASK_ALL, 0x07FF0060);
		write8(MCU, read8(MCU) & ~MCU_NOW_IS_OOB);
	}

	// §6.6 step 4: reset, wait for the bit to clear itself
	bool reset() const
	{
		write8(CHIP_COMMAND, COMMAND_RESET);
		const auto start = uptime::milliseconds();
		while ((read8(CHIP_COMMAND) & COMMAND_RESET) != 0) {
			if (uptime::milliseconds() - start > RESET_TIMEOUT) {
				return false;
			}
			asm volatile("pause");
		}
		return true;
	}

	// §7.3, the essential part
	void start_hardware() const
	{
		write8(CONFIG_LOCK, CONFIG_UNLOCK);
		write16(C_PLUS_COMMAND, read16(C_PLUS_COMMAND) & ~C_PLUS_OFFLOADS);
		write8(MAX_TX_PACKET, chip_.family == Family::RTL8169 ? 0x3F	// 8169: no early TX
			: chip_.family == Family::RTL8168_OLD ? 63 : 0x27);
		write16(INTERRUPT_MITIGATION, 0);
		write16(RX_MAX_SIZE, BUFFER_SIZE);
		if (chip_.family == Family::RTL8168_EVL) {
			start_8168evl();
		}
		const auto receive_ring = memory::physical(reinterpret_cast<std::uintptr_t>(receive_ring_));
		const auto send_ring = memory::physical(reinterpret_cast<std::uintptr_t>(send_ring_));
		write32(TX_RING_HIGH, 0);	// high half first (§6.1)
		write32(TX_RING_LOW, send_ring);
		write32(RX_RING_HIGH, 0);
		write32(RX_RING_LOW, receive_ring);
		write8(CONFIG_LOCK, CONFIG_LOCKED);
		read8(CHIP_COMMAND);	// "PCI commit"
		write8(CHIP_COMMAND, COMMAND_TX_ENABLE | COMMAND_RX_ENABLE);
		const std::uint32_t rx_base = chip_.family == Family::RTL8169 ? RX_FIFO_NONE | RX_DMA_BURST
			: chip_.family == Family::RTL8168_OLD ? RX_128_INT_ENABLE | RX_MULTI_ENABLE | RX_DMA_BURST
			: RX_128_INT_ENABLE | RX_MULTI_ENABLE | RX_DMA_BURST | RX_EARLY_OFF;
		write32(RX_CONFIG, rx_base | RX_ACCEPT_MINE | RX_ACCEPT_BROADCAST);
		write32(TX_CONFIG, TX_DMA_BURST | TX_GAP | (chip_.family == Family::RTL8168_EVL || chip_.family == Family::RTL8168_G
			? TX_AUTO_FIFO : 0));
		write32(MAR0, 0);	// no multicast
		write32(MAR0 + 4, 0);
		if (chip_.family == Family::RTL8168_G) {
			write32(MISC, read32(MISC) & ~MISC_RX_GATE);	// receive again
		}
		write16(INTERRUPT_STATUS, 0xFFFF);
		if (__atomic_load_n(&has_interrupts_, __ATOMIC_ACQUIRE)) {
			write16(INTERRUPT_MASK, RECEIVE_EVENTS);	// again after a restart: the reset cleared it
		}
	}

	// The ring (its frames follow each other) and the buffers for its
	// descriptors; false without memory
	template <std::uint32_t COUNT>
	bool make_ring(Descriptor *&ring, std::uintptr_t (&buffers)[COUNT]) const
	{
		const auto descriptors = memory::allocate_dma((COUNT * sizeof(Descriptor) + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE);
		const auto pages = allocate_pages(COUNT / BUFFERS_PER_PAGE);
		if (descriptors == 0 || pages == 0) {
			return false;
		}
		ring = reinterpret_cast<Descriptor *>(descriptors);
		for (std::uint32_t i = 0; i < COUNT; ++i) {
			buffers[i] = pages + i * BUFFER_SIZE;
		}
		return true;
	}

	// Both rings empty and from their start, the chip (just reset) going on them
	void start_rings()
	{
		for (std::uint32_t i = 0; i < RECEIVE_DESCRIPTORS; ++i) {
			give_to_card(i);
		}
		receive_next_ = 0;
		for (std::uint32_t i = 0; i < SEND_DESCRIPTORS; ++i) {
			send_ring_[i].options1 = 0;
		}
		send_next_ = 0;
		start_hardware();
	}

	// The receive ring is empty (receive_lock_ held). If it was full in the
	// meantime the chip has stopped receiving for good (seen on an 8168E):
	// reset and started again. What it still had to send is lost, as on a wire.
	void recover_from_overrun()
	{
		if ((read16(INTERRUPT_STATUS) & RX_OVERRUN) == 0) {
			return;
		}
		const qos::SpinLock::Hold hold{send_lock_};
		if (reset()) {
			start_rings();
			debug::print("r8169: more arrived than fitted, card restarted\n");
		}
	}

	// A receive descriptor back to the card, empty
	void give_to_card(const std::uint32_t index)
	{
		auto &descriptor = receive_ring_[index];
		descriptor.address = memory::physical(receive_buffers_[index]);
		descriptor.options2 = 0;
		barrier();
		descriptor.options1 = OWNED_BY_NIC | (index == RECEIVE_DESCRIPTORS - 1 ? END_OF_RING : 0) | BUFFER_SIZE;
	}

	bool has_interrupts_ = false;	// only atomically
	std::uintptr_t registers_;
	const Chip &chip_;
	qos::net::MacAddress mac_{};
	Descriptor *receive_ring_ = nullptr;
	std::uintptr_t receive_buffers_[RECEIVE_DESCRIPTORS]{};
	std::uint32_t receive_next_ = 0;
	qos::SpinLock receive_lock_;
	Descriptor *send_ring_ = nullptr;
	std::uintptr_t send_buffers_[SEND_DESCRIPTORS]{};
	std::uint32_t send_next_ = 0;
	qos::SpinLock send_lock_;
};

// The cards, made by init(); the
// list doesn't change after that
std::vector<Card *> *cards;

// The first memory BAR (§4: the 8168's first is I/O ports)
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

// "r8169 card 0: RTL8168H (XID 541), 52:54:00:12:34:56 on PCI 05:00.0, link up"
void print_found(const std::uint32_t number, const pci::Device &device, const std::uint32_t xid, const Card *card)
{
	std::string line = "r8169 card ";
	line += static_cast<char>('0' + number % 10);
	line += ": ";
	if (card != nullptr) {
		line += card->chip().name;
		line += " (XID ";
	} else {
		line += "unknown chip (XID ";
	}
	append_hex(line, xid, 3);
	line += ")";
	if (card != nullptr) {
		line += ", ";
		const auto mac = card->mac_address();
		for (std::uint32_t i = 0; i < qos::net::MAC_SIZE; ++i) {
			if (i != 0) {
				line += ':';
			}
			append_hex(line, mac.bytes[i], 2);
		}
	}
	line += " on PCI ";
	append_hex(line, device.bus, 2);
	line += ':';
	append_hex(line, device.slot, 2);
	line += '.';
	append_hex(line, device.function, 1);
	if (card != nullptr) {
		line += card->is_link_up() ? ", link up" : ", no link";
		line += card->is_polled() ? ", polled" : ", MSI";
	}
	line += '\n';
	debug::print(line);
}

// A card's interrupt (interrupts::attach): on the boot processor, interrupts off
void on_interrupt(const std::uintptr_t card)
{
	reinterpret_cast<const Card *>(card)->acknowledge();
}

// Its interrupt as a message (MSI), if the card has them; whether
bool take_interrupt(Card &card, const std::uint32_t index)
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

void find_cards()
{
	cards = new std::vector<Card *>;
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device); ++index) {
		if (!qos::hardware::is_driven(DRIVEN, device)) {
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
		const auto tx_config = *reinterpret_cast<volatile std::uint32_t *>(mapped + TX_CONFIG);
		if (tx_config == 0xFFFFFFFF) {
			continue;	// §3.2: unreachable
		}
		const auto xid = (tx_config >> 20) & XID_MASK;
		const auto *chip = chip_of(xid);
		if (chip == nullptr) {
			print_found(cards->size(), device, xid, nullptr);
			continue;
		}
		auto *card = new Card{mapped, *chip};
		if (!card->start()) {
			debug::print("r8169: the chip didn't start\n");
			delete card;	// what its rings took stays on the heap
			continue;
		}
		if (!take_interrupt(*card, index)) {
			debug::print("r8169: no MSI: the card is polled\n");
		}
		print_found(cards->size(), device, xid, card);
		if (!netdev::add("r8169", cards->size(), reinterpret_cast<std::uintptr_t>(static_cast<qos::net::NetworkDevice *>(card)))) {
			debug::print("r8169: a card not registered with netdev (its table is full): not usable\n");
		}
		cards->push_back(card);
	}
}

} // namespace r8169::cards::detail

namespace r8169::cards {

void find()
{
	detail::find_cards();
}

std::uint32_t count()
{
	return detail::cards->size();
}

} // namespace r8169::cards
