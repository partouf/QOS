#pragma once

// A high-speed device on an EHCI controller: its control endpoint and, for a
// disk, its two bulk endpoints (bulk.h)

#include "bulk.h"
#include "ehci.h"
#include "ehci_registers.h"
#include "standard.h"

#include <cstdint>
#include <optional>
#include <span>

namespace usb::ehci {

class Device final : public BulkDevice {
public:
	// At address 0, just reset; false if there is no memory
	bool start(Controller &controller);
	bool set_address(std::uint8_t address);

	// What a request answers, at most length bytes of it, until the next one
	std::span<const std::uint8_t> ask(const standard::Setup &setup);
	bool configure(const standard::EndpointDescriptor &out, const standard::EndpointDescriptor &in, std::uint8_t configuration);

	Moved send(std::uint32_t physical, std::uint32_t bytes, std::uint32_t milliseconds) override;
	Moved receive(std::uint32_t physical, std::uint32_t bytes, std::uint32_t milliseconds) override;
	bool recover() override;
	bool request(std::uint8_t type, std::uint8_t request, std::uint16_t value, std::uint16_t index) override;
	std::optional<std::uint8_t> ask_byte(std::uint8_t type, std::uint8_t request, std::uint16_t value,
		std::uint16_t index) override;

private:
	static constexpr std::uint32_t TRANSFERS = 6;	// of one queue
	// An endpoint: a queue head, what it is to do, and an empty transfer at
	// which it stops after a short packet
	struct Queue {
		volatile std::uint32_t *head = nullptr;
		std::uint32_t physical = 0;
		std::uint8_t address = 0;	// the endpoint's

		volatile std::uint32_t *transfer(const std::uint32_t index) const { return head + QUEUE_WORDS + index * TRANSFER_WORDS; }
		std::uint32_t transfer_physical(const std::uint32_t index) const
		{
			return physical + (QUEUE_WORDS + index * TRANSFER_WORDS) * 4;
		}
	};

	bool start_queue(Queue &queue, std::uint8_t endpoint_address, std::uint32_t max_packet, bool is_control);
	static void fill(const Queue &queue, std::uint32_t index, bool is_last, std::uint32_t state, std::uint32_t physical,
		std::uint32_t bytes);
	// The first count transfers of queue, carried out
	static Outcome run(const Queue &queue, std::uint32_t count, std::uint32_t milliseconds);
	static Moved move(const Queue &queue, std::uint32_t direction, std::uint32_t physical, std::uint32_t bytes,
		std::uint32_t milliseconds);
	std::optional<std::uint32_t> control(const standard::Setup &setup);
	bool clear(const Queue &queue);

	Controller *controller_ = nullptr;
	std::uint8_t address_ = 0;
	Queue control_;
	Queue out_;
	Queue in_;
	std::uintptr_t buffer_ = 0;	// a page: a setup packet, then the data
	std::uint32_t buffer_physical_ = 0;
};

} // namespace usb::ehci
