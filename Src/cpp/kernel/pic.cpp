// The two 8259 PICs, moved out of the way (see qos/kernel/pic.h)
#include "qos/kernel/pic.h"
#include "qos/io.h"

#include <cstdint>

// Internal to this file
namespace qos::pic::detail {

constexpr std::uint16_t MASTER_COMMAND = 0x20;
constexpr std::uint16_t MASTER_DATA = 0x21;
constexpr std::uint16_t SLAVE_COMMAND = 0xA0;
constexpr std::uint16_t SLAVE_DATA = 0xA1;

constexpr std::uint8_t ICW1_INIT = 0x11;	// initialise, ICW4 follows (edge-triggered, cascaded)
constexpr std::uint8_t ICW3_MASTER = 0x04;	// the slave hangs on IRQ 2
constexpr std::uint8_t ICW3_SLAVE = 0x02;	// its cascade identity
constexpr std::uint8_t ICW4_8086 = 0x01;
constexpr std::uint8_t OCW3_READ_ISR = 0x0B;	// next read of the command port: in-service register
constexpr std::uint8_t EOI = 0x20;
constexpr std::uint8_t ALL_MASKED = 0xFF;

std::uint32_t spurious_interrupts;

// A short delay between commands for old PICs (port 0x80: POST codes, unused)
void io_delay()
{
	outb(0x80, 0);
}

} // namespace qos::pic::detail

using namespace qos::pic::detail;

namespace qos::pic {

QOS_CALL void init()
{
	outb(MASTER_COMMAND, ICW1_INIT);
	io_delay();
	outb(SLAVE_COMMAND, ICW1_INIT);
	io_delay();
	outb(MASTER_DATA, MASTER_VECTOR);	// ICW2: vector base
	io_delay();
	outb(SLAVE_DATA, SLAVE_VECTOR);
	io_delay();
	outb(MASTER_DATA, ICW3_MASTER);
	io_delay();
	outb(SLAVE_DATA, ICW3_SLAVE);
	io_delay();
	outb(MASTER_DATA, ICW4_8086);
	io_delay();
	outb(SLAVE_DATA, ICW4_8086);
	io_delay();
	outb(MASTER_DATA, ALL_MASKED);		// OCW1: the masks
	outb(SLAVE_DATA, ALL_MASKED);
}

QOS_CALL std::uint16_t masks()
{
	return static_cast<std::uint16_t>(inb(MASTER_DATA) | (inb(SLAVE_DATA) << 8));
}

QOS_CALL bool is_spurious(const std::uint8_t irq)
{
	if (irq != 7 && irq != 15) {
		return false;
	}
	const auto command = irq == 7 ? MASTER_COMMAND : SLAVE_COMMAND;
	outb(command, OCW3_READ_ISR);
	return (inb(command) & 0x80) == 0;	// set: really in service, a real IRQ 7 / 15
}

QOS_CALL void ignore_spurious(const std::uint8_t irq)
{
	if (irq == 15) {
		outb(MASTER_COMMAND, EOI);	// the master did take the cascade on IRQ 2
	}
	++spurious_interrupts;
}

QOS_CALL std::uint32_t spurious_count()
{
	return spurious_interrupts;
}

} // namespace qos::pic
