// A high-speed device on an EHCI controller (see ehci_device.h)
#include "ehci_device.h"
#include "rings.h"

#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace usb::ehci::detail {

constexpr std::uint32_t CONTROL_TIME = 1000;	// milliseconds
constexpr std::uint32_t DATA_OFFSET = 64;	// in the buffer page, after the setup packet
constexpr std::uint32_t PAGE = 4096;
constexpr std::uint32_t MOST_DATA = PAGE - DATA_OFFSET;
constexpr std::uint32_t HIGH_SPEED_CONTROL_PACKET = 64;	// 5.5.3: always

// What was written before is there before what comes after: the controller
// reads memory itself
void barrier() { asm volatile("" : : : "memory"); }

} // namespace usb::ehci::detail

namespace usb::ehci {

bool Device::start_queue(Queue &queue, const std::uint8_t endpoint_address, const std::uint32_t max_packet, const bool is_control)
{
	const auto page = xhci::allocate_page(queue.physical);	// zeroed
	if (page == 0) {
		return false;
	}
	queue.head = reinterpret_cast<volatile std::uint32_t *>(page);
	queue.address = endpoint_address;
	queue.head[QUEUE_ENDPOINT] = address_ | (endpoint_address & 0xFu) << 8 | ENDPOINT_HIGH_SPEED | max_packet << 16
		| (is_control ? ENDPOINT_TOGGLE_IN_TRANSFER : 0);
	queue.head[QUEUE_SPLITS] = ONE_PER_MICROFRAME;
	queue.head[QUEUE_NEXT] = LINK_END;
	queue.head[QUEUE_ALTERNATE] = LINK_END;
	auto *const stop = queue.transfer(TRANSFERS);
	stop[TRANSFER_NEXT] = LINK_END;
	stop[TRANSFER_ALTERNATE] = LINK_END;
	controller_->add_queue(queue.head, queue.physical);
	return true;
}

bool Device::start(Controller &controller)
{
	controller_ = &controller;
	buffer_ = xhci::allocate_page(buffer_physical_);
	return buffer_ != 0 && start_queue(control_, 0, detail::HIGH_SPEED_CONTROL_PACKET, true);
}

bool Device::set_address(const std::uint8_t address)
{
	constexpr std::uint8_t SET_ADDRESS = 5;
	constexpr std::uint32_t TIME_TO_TAKE_IT = 10;	// milliseconds; 9.2.6.3: 2
	if (!request(0, SET_ADDRESS, address, 0)) {
		return false;
	}
	address_ = address;
	control_.head[QUEUE_ENDPOINT] = (control_.head[QUEUE_ENDPOINT] & ~0x7Fu) | address;
	const auto start = uptime::milliseconds();
	while (uptime::milliseconds() - start < TIME_TO_TAKE_IT) {
		asm volatile("pause");
	}
	return true;
}

void Device::fill(const Queue &queue, const std::uint32_t index, const bool is_last, const std::uint32_t state,
	const std::uint32_t physical, const std::uint32_t bytes)
{
	constexpr std::uint32_t PAGES = 5;
	auto *const transfer = queue.transfer(index);
	transfer[TRANSFER_NEXT] = is_last ? LINK_END : queue.transfer_physical(index + 1);
	transfer[TRANSFER_ALTERNATE] = queue.transfer_physical(TRANSFERS);
	transfer[TRANSFER_PAGES] = physical;
	for (std::uint32_t page = 1; page < PAGES; ++page) {
		transfer[TRANSFER_PAGES + page] = physical / detail::PAGE * detail::PAGE + page * detail::PAGE;
	}
	transfer[TRANSFER_STATE] = state | state_bytes(bytes) | STATE_THREE_TRIES | STATE_ACTIVE;
}

Device::Outcome Device::run(const Queue &queue, const std::uint32_t count, const std::uint32_t milliseconds)
{
	constexpr std::uint32_t LOOKS_WITHOUT_REST = 200;
	constexpr std::uint32_t REST = 100;	// microseconds
	auto *const head = queue.head;
	const auto toggle = head[QUEUE_STATE] & STATE_TOGGLE;
	// halted, the controller leaves it alone while it changes
	head[QUEUE_STATE] = toggle | STATE_HALTED;
	detail::barrier();
	head[QUEUE_NEXT] = queue.transfer_physical(0);
	head[QUEUE_ALTERNATE] = LINK_END;
	detail::barrier();
	head[QUEUE_STATE] = toggle;

	const auto start = uptime::milliseconds();
	for (std::uint32_t looks = 0;; ++looks) {
		for (std::uint32_t i = 0; i < count; ++i) {
			const auto state = queue.transfer(i)[TRANSFER_STATE];
			if ((state & STATE_ACTIVE) != 0) {
				break;	// not that far yet
			}
			if ((state & STATE_HALTED) != 0) {
				return (state & STATE_ERRORS) == 0 ? Outcome::STALLED : Outcome::FAILED;
			}
			if (i + 1 == count || bytes_left(state) != 0) {	// a short packet ends it
				return Outcome::DONE;
			}
		}
		if (uptime::milliseconds() - start >= milliseconds) {
			return Outcome::FAILED;
		}
		if (looks < LOOKS_WITHOUT_REST) {
			asm volatile("pause");
		} else {
			uptime::nap(REST);
		}
	}
}

BulkDevice::Moved Device::move(const Queue &queue, const std::uint32_t direction, const std::uint32_t physical,
	const std::uint32_t bytes, const std::uint32_t milliseconds)
{
	constexpr std::uint32_t PIECE = 16 * 1024;	// five pages hold that wherever it starts
	static_assert(MOST_BYTES / PIECE <= TRANSFERS);
	const auto count = std::max((bytes + PIECE - 1) / PIECE, 1u);
	for (std::uint32_t i = 0; i < count; ++i) {
		fill(queue, i, i + 1 == count, direction, physical + i * PIECE, std::min(PIECE, bytes - i * PIECE));
	}
	const auto outcome = run(queue, count, milliseconds);
	std::uint32_t left = 0;
	for (std::uint32_t i = 0; i < count; ++i) {
		left += bytes_left(queue.transfer(i)[TRANSFER_STATE]);
	}
	return {outcome, outcome == Outcome::DONE ? bytes - left : 0};
}

// How many bytes of data it moved (in the buffer); nothing if it failed
std::optional<std::uint32_t> Device::control(const standard::Setup &setup)
{
	const bool is_in = (setup.request_type & standard::DEVICE_TO_HOST) != 0;
	const std::uint32_t length = std::min<std::uint32_t>(setup.length, detail::MOST_DATA);
	memcpy(reinterpret_cast<void *>(buffer_), &setup, sizeof(setup));
	std::uint32_t count = 0;
	fill(control_, count++, false, STATE_SETUP, buffer_physical_, sizeof(setup));
	if (length != 0) {
		fill(control_, count++, false, (is_in ? STATE_IN : STATE_OUT) | STATE_TOGGLE, buffer_physical_ + detail::DATA_OFFSET, length);
		// a short answer is fine: on to the last one
		control_.transfer(1)[TRANSFER_ALTERNATE] = control_.transfer_physical(2);
	}
	fill(control_, count++, true, (length != 0 && is_in ? STATE_OUT : STATE_IN) | STATE_TOGGLE, 0, 0);
	auto outcome = run(control_, count, detail::CONTROL_TIME);
	const auto left = length != 0 ? bytes_left(control_.transfer(1)[TRANSFER_STATE]) : 0;
	if (outcome == Outcome::DONE && left != 0) {	// run() saw the short one: the last goes on
		const auto start = uptime::milliseconds();
		while ((control_.transfer(count - 1)[TRANSFER_STATE] & STATE_ACTIVE) != 0
			&& uptime::milliseconds() - start < detail::CONTROL_TIME) {
			asm volatile("pause");
		}
		outcome = (control_.transfer(count - 1)[TRANSFER_STATE] & (STATE_ACTIVE | STATE_HALTED)) == 0 ? Outcome::DONE : Outcome::FAILED;
	}
	if (outcome != Outcome::DONE) {
		static_cast<void>(clear(control_));
		return std::nullopt;
	}
	return length - left;
}

// Nothing to do any more, whatever it was at, and its toggle at the start
bool Device::clear(const Queue &queue)
{
	const bool is_stopped = controller_->stop_queues();
	queue.head[QUEUE_STATE] = STATE_HALTED;
	detail::barrier();
	queue.head[QUEUE_NEXT] = LINK_END;
	queue.head[QUEUE_ALTERNATE] = LINK_END;
	detail::barrier();
	queue.head[QUEUE_STATE] = 0;
	return controller_->start_queues() && is_stopped;
}

std::span<const std::uint8_t> Device::ask(const standard::Setup &setup)
{
	return {reinterpret_cast<const std::uint8_t *>(buffer_ + detail::DATA_OFFSET), control(setup).value_or(0)};
}

bool Device::request(const std::uint8_t type, const std::uint8_t request, const std::uint16_t value, const std::uint16_t index)
{
	return control(standard::Setup{type, request, value, index, 0}).has_value();
}

std::optional<std::uint8_t> Device::ask_byte(const std::uint8_t type, const std::uint8_t request, const std::uint16_t value,
	const std::uint16_t index)
{
	const auto answer = ask(standard::Setup{type, request, value, index, 1});
	return answer.size() == 1 ? std::optional{answer[0]} : std::nullopt;
}

bool Device::configure(const standard::EndpointDescriptor &out, const standard::EndpointDescriptor &in,
	const std::uint8_t configuration)
{
	return request(0, standard::SET_CONFIGURATION, configuration, 0) && start_queue(out_, out.address, out.max_packet & 0x7FF, false)
		&& start_queue(in_, in.address, in.max_packet & 0x7FF, false);
}

BulkDevice::Moved Device::send(const std::uint32_t physical, const std::uint32_t bytes, const std::uint32_t milliseconds)
{
	return move(out_, STATE_OUT, physical, bytes, milliseconds);
}

BulkDevice::Moved Device::receive(const std::uint32_t physical, const std::uint32_t bytes, const std::uint32_t milliseconds)
{
	return move(in_, STATE_IN, physical, bytes, milliseconds);
}

bool Device::recover()
{
	constexpr std::uint8_t ENDPOINT_HALT = 0;
	constexpr std::uint8_t TO_ENDPOINT = 0x02;
	bool is_ready = true;
	for (const auto *queue : {&out_, &in_}) {
		is_ready = clear(*queue) && is_ready;
		is_ready = request(TO_ENDPOINT, standard::CLEAR_FEATURE, ENDPOINT_HALT, queue->address) && is_ready;
	}
	return is_ready;
}

} // namespace usb::ehci
