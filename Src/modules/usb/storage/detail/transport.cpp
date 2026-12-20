// A USB disk's Bulk-Only Transport (see transport.h)
#include "storage/detail/transport.h"
#include "standard.h"


#include "qos/modules/debug.h"
#include "qos/modules/fs.h"
#include "qos/modules/memory.h"
#include "qos/modules/uptime.h"
#include "qos/text_line.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace usb::storage::detail {

char *Device::data() const
{
	return reinterpret_cast<char *>(memory + PAGE);
}

Hold::Hold(Device &device) : device_{device}
{
	while (__atomic_exchange_n(&device_.is_taken, 1, __ATOMIC_ACQUIRE) != 0) {
		uptime::nap(REST);
	}
}

Hold::~Hold()
{
	__atomic_store_n(&device_.is_taken, 0, __ATOMIC_RELEASE);
}

std::uint32_t big_endian(const void *from)
{
	std::uint32_t value;
	memcpy(&value, from, sizeof(value));
	return __builtin_bswap32(value);
}

// The device held for all below

void start_anew(Device &device)
{
	const bool is_reset = device.bulk->request(standard::TYPE_CLASS | standard::TO_INTERFACE, RESET, 0, device.interface);
	if (!device.bulk->recover() || !is_reset) {
		device.is_gone = true;
	}
}

// bytes to unit, then up to data_bytes of its answer into data()
Result carry_out(Device &device, const std::uint8_t unit, const std::span<const std::uint8_t> bytes,
	const std::uint32_t data_bytes)
{
	using Outcome = BulkDevice::Outcome;
	if (device.is_gone) {
		return Result::FAILED;
	}
	Command command{COMMAND_SIGNATURE, ++device.tag, data_bytes, DATA_IN, unit, static_cast<std::uint8_t>(bytes.size()), {}};
	memcpy(command.bytes, bytes.data(), bytes.size());
	memcpy(reinterpret_cast<void *>(device.memory), &command, sizeof(command));
	if (device.bulk->send(device.physical, sizeof(command), COMMAND_TIME).outcome != Outcome::DONE) {
		start_anew(device);
		return Result::FAILED;
	}
	std::uint32_t received = 0;
	if (data_bytes != 0) {
		const auto moved = device.bulk->receive(device.physical + Device::PAGE, data_bytes, COMMAND_TIME);
		if (moved.outcome == Outcome::FAILED || (moved.outcome == Outcome::STALLED && !device.bulk->recover())) {
			start_anew(device);
			return Result::FAILED;
		}
		received = moved.bytes;
	}
	auto moved = device.bulk->receive(device.physical + ANSWER_OFFSET, sizeof(Answer), COMMAND_TIME);
	if (moved.outcome == Outcome::STALLED && device.bulk->recover()) {	// 6.7.2: once more then
		moved = device.bulk->receive(device.physical + ANSWER_OFFSET, sizeof(Answer), COMMAND_TIME);
	}
	Answer answer;
	memcpy(&answer, reinterpret_cast<const void *>(device.memory + ANSWER_OFFSET), sizeof(answer));
	if (moved.outcome != Outcome::DONE || moved.bytes != sizeof(answer) || answer.signature != ANSWER_SIGNATURE
		|| answer.tag != device.tag || answer.status > 1) {
		start_anew(device);
		return Result::FAILED;
	}
	if (answer.status == 1) {
		return Result::REFUSED;
	}
	const bool may_be_short = bytes[0] == INQUIRY || bytes[0] == REQUEST_SENSE;
	return received == data_bytes || may_be_short ? Result::DONE : Result::FAILED;
}

// The same, and why if it is refused
Result ask(Device &device, const std::uint8_t unit, const std::span<const std::uint8_t> bytes, const std::uint32_t data_bytes)
{
	const auto result = carry_out(device, unit, bytes, data_bytes);
	if (result == Result::REFUSED) {
		constexpr std::uint8_t SENSE[] = {REQUEST_SENSE, 0, 0, 0, SENSE_BYTES, 0};
		memset(device.data(), 0, SENSE_BYTES);
		device.sense = {};
		if (carry_out(device, unit, SENSE, SENSE_BYTES) == Result::DONE) {
			device.sense = {static_cast<std::uint8_t>(device.data()[2] & 0xF), static_cast<std::uint8_t>(device.data()[12])};
		}
	}
	return result;
}

} // namespace usb::storage::detail
