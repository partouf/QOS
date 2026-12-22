// One BCM5709/5716 as registers (chip.h)
#include "chip.h"

#include "registers.h"

#include "qos/modules/pci.h"
#include "qos/modules/uptime.h"

namespace bce::chip::detail {

constexpr std::uint32_t MDIO_TIMEOUT = 5;	// milliseconds; a transaction takes about 30 microseconds
constexpr std::uint32_t CONTEXT_TIMEOUT = 2;	// milliseconds

// Register writes must come after the memory writes before them (the
// descriptors the chip reads): x86 keeps stores in order, the compiler must too
void barrier()
{
	asm volatile("" : : : "memory");
}

// Whether more than milliseconds have passed since start
bool has_passed(const std::uint32_t start, const std::uint32_t milliseconds)
{
	return uptime::milliseconds() - start > milliseconds;
}

} // namespace bce::chip::detail

namespace bce::chip {

void wait_milliseconds(const std::uint32_t milliseconds)
{
	const auto start = uptime::milliseconds();
	while (!detail::has_passed(start, milliseconds)) {
		asm volatile("pause");
	}
}

Chip::Chip(const std::uintptr_t registers, const Location location) : registers_{registers}, location_{location} {}

const Location &Chip::location() const
{
	return location_;
}

std::uint32_t Chip::read(const std::uint32_t offset) const
{
	detail::barrier();
	return *reinterpret_cast<volatile std::uint32_t *>(registers_ + offset);
}

void Chip::write(const std::uint32_t offset, const std::uint32_t value) const
{
	detail::barrier();
	*reinterpret_cast<volatile std::uint32_t *>(registers_ + offset) = value;
}

void Chip::write16(const std::uint32_t offset, const std::uint16_t value) const
{
	detail::barrier();
	*reinterpret_cast<volatile std::uint16_t *>(registers_ + offset) = value;
}

void Chip::set_bits(const std::uint32_t offset, const std::uint32_t bits) const
{
	write(offset, read(offset) | bits);
}

void Chip::clear_bits(const std::uint32_t offset, const std::uint32_t bits) const
{
	write(offset, read(offset) & ~bits);
}

void Chip::enable_window() const
{
	pci::write(location_.bus, location_.slot, location_.function, registers::PCI_MISC_CONFIG,
		registers::MISC_CONFIG_WINDOW_ENABLE | registers::MISC_CONFIG_MAILBOX_WORD_SWAP);
}

std::uint32_t Chip::read_internal(const std::uint32_t address)
{
	const qos::SpinLock::Hold hold{window_lock_};
	write(registers::WINDOW_ADDRESS, address);
	return read(registers::WINDOW_DATA);
}

void Chip::write_internal(const std::uint32_t address, const std::uint32_t value)
{
	const qos::SpinLock::Hold hold{window_lock_};
	write(registers::WINDOW_ADDRESS, address);
	write(registers::WINDOW_DATA, value);
}

void Chip::find_shared_memory()
{
	const auto signature = read_internal(registers::SHARED_SIGNATURE);
	if ((signature & registers::SHARED_SIGNATURE_MASK) == registers::SHARED_SIGNATURE_VALUE) {
		shared_base_ = read_internal(registers::SHARED_BASE_OF_FUNCTION_0 + 4u * location_.function);
	} else {
		shared_base_ = registers::SHARED_BASE_FIXED;
	}
}

std::uint32_t Chip::shared_base() const
{
	return shared_base_;
}

std::uint32_t Chip::read_shared(const std::uint32_t offset)
{
	return read_internal(shared_base_ + offset);
}

void Chip::write_shared(const std::uint32_t offset, const std::uint32_t value)
{
	write_internal(shared_base_ + offset, value);
}

bool Chip::try_write_shared(const std::uint32_t offset, const std::uint32_t value)
{
	const qos::interrupts::Off off;
	if (!window_lock_.try_lock()) {
		return false;
	}
	write(registers::WINDOW_ADDRESS, shared_base_ + offset);
	write(registers::WINDOW_DATA, value);
	window_lock_.unlock();
	return true;
}

std::optional<std::uint32_t> Chip::try_read_shared(const std::uint32_t offset)
{
	const qos::interrupts::Off off;
	if (!window_lock_.try_lock()) {
		return std::nullopt;
	}
	write(registers::WINDOW_ADDRESS, shared_base_ + offset);
	const auto value = read(registers::WINDOW_DATA);
	window_lock_.unlock();
	return value;
}

bool Chip::write_context(const std::uint32_t connection, const std::uint32_t offset, const std::uint32_t value) const
{
	write(registers::CONTEXT_WRITE_DATA, value);
	write(registers::CONTEXT_WRITE_CONTROL, ((connection << registers::CONTEXT_SHIFT) + offset) | registers::CONTEXT_WRITE_BUSY);
	const auto start = uptime::milliseconds();
	while ((read(registers::CONTEXT_WRITE_CONTROL) & registers::CONTEXT_WRITE_BUSY) != 0) {
		if (detail::has_passed(start, detail::CONTEXT_TIMEOUT)) {
			return false;
		}
	}
	return true;
}

std::uint32_t Chip::mdio_transaction(const std::uint32_t command) const
{
	write(registers::MDIO_COMMAND, command | registers::MDIO_BUSY | registers::MDIO_NO_EXTENSION
		| registers::PHY_ADDRESS << registers::MDIO_PHY_SHIFT);
	const auto start = uptime::milliseconds();
	auto answer = read(registers::MDIO_COMMAND);
	while ((answer & registers::MDIO_BUSY) != 0 && !detail::has_passed(start, detail::MDIO_TIMEOUT)) {
		answer = read(registers::MDIO_COMMAND);
	}
	if ((answer & registers::MDIO_BUSY) != 0) {
		return answer;
	}
	read(registers::MDIO_COMMAND);	// a moment for the data to settle
	return read(registers::MDIO_COMMAND);
}

std::optional<std::uint16_t> Chip::read_phy(const std::uint32_t reg)
{
	const qos::SpinLock::Hold hold{mdio_lock_};
	const auto answer = mdio_transaction(registers::MDIO_READ | reg << registers::MDIO_REGISTER_SHIFT);
	if ((answer & registers::MDIO_BUSY) != 0) {
		return std::nullopt;
	}
	return static_cast<std::uint16_t>(answer & registers::MDIO_DATA_MASK);
}

bool Chip::write_phy(const std::uint32_t reg, const std::uint16_t value)
{
	const qos::SpinLock::Hold hold{mdio_lock_};
	const auto answer = mdio_transaction(registers::MDIO_WRITE | reg << registers::MDIO_REGISTER_SHIFT | value);
	return (answer & registers::MDIO_BUSY) == 0;
}

std::optional<std::uint16_t> Chip::try_read_phy(const std::uint32_t reg)
{
	const qos::interrupts::Off off;
	if (!mdio_lock_.try_lock()) {
		return std::nullopt;
	}
	const auto answer = mdio_transaction(registers::MDIO_READ | reg << registers::MDIO_REGISTER_SHIFT);
	mdio_lock_.unlock();
	if ((answer & registers::MDIO_BUSY) != 0) {
		return std::nullopt;
	}
	return static_cast<std::uint16_t>(answer & registers::MDIO_DATA_MASK);
}

bool Chip::tell_bootcode(const std::uint32_t message)
{
	++message_sequence_;
	const std::uint32_t sent = message | message_sequence_;
	write_shared(registers::SHARED_DRIVER_MAILBOX, sent);
	const auto start = uptime::milliseconds();
	for (;;) {
		last_answer_ = read_shared(registers::SHARED_BOOTCODE_MAILBOX);
		if ((last_answer_ & registers::MESSAGE_SEQUENCE_MASK) == message_sequence_) {
			return true;
		}
		if (detail::has_passed(start, registers::BOOTCODE_ANSWER_TIMEOUT)) {
			break;
		}
		wait_milliseconds(1);
	}
	if ((message & registers::MESSAGE_STEP_MASK) != registers::STEP_BEFORE_RESET) {
		write_shared(registers::SHARED_DRIVER_MAILBOX, (sent & ~registers::MESSAGE_CODE_MASK) | registers::MESSAGE_GAVE_UP);
	}
	return false;
}

std::uint32_t Chip::last_bootcode_answer() const
{
	return last_answer_;
}

bool Chip::pulse()
{
	const auto sequence = static_cast<std::uint16_t>((pulse_sequence_ + 1) & registers::DRIVER_PULSE_SEQUENCE_MASK);
	if (!try_write_shared(registers::SHARED_DRIVER_PULSE, sequence)) {
		return false;
	}
	pulse_sequence_ = sequence;
	return true;
}

} // namespace bce::chip
