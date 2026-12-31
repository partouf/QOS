#pragma once
// An NVMe controller: started, asked what it has, read from. It polls: its
// interrupts stay masked. Data goes through a buffer of its own, so callers'
// can be anywhere. So far it sends no command that writes.
#include "identify.h"
#include "ring_pair.h"

#include "qos/spinlock.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace nvme {

class Controller {
public:
	static constexpr std::uint32_t MOST_BYTES = 64 * 1024;	// of data in a command

	// registers: BAR 0 mapped, size bytes
	Controller(std::uintptr_t registers, std::uint32_t size) : registers_{registers}, size_{size} {}

	// Ready for commands; what is wrong if it isn't, else ""
	std::string_view start();

	std::string_view model() const { return {model_, model_length_}; }
	std::uint32_t version() const;

	// The namespaces' numbers into numbers, ascending; how many
	std::uint32_t namespaces(std::span<std::uint32_t> numbers);
	bool facts(std::uint32_t name_space, identify::NamespaceFacts &facts);

	// count 512-byte sectors from sector on
	bool read(std::uint32_t name_space, const identify::NamespaceFacts &facts, std::uint64_t sector, std::uint32_t count,
		std::uint8_t *out);
	// The health log's first out.size() bytes (at most a page)
	bool health(std::span<std::uint8_t> out);

private:
	std::uint32_t read_register(std::uint32_t offset) const;
	void write_register(std::uint32_t offset, std::uint32_t value);
	void write_address(std::uint32_t offset, std::uint64_t address);
	bool wait_ready(bool is_ready, std::uint32_t timeout_ms) const;

	// Off, on again with empty rings, the ring pair for reading made
	std::string_view start_rings();
	bool admin(Admin operation, std::uint32_t name_space, std::uint32_t bytes, std::uint32_t argument0,
		std::uint32_t argument1 = 0);
	bool ask(std::uint32_t what, std::uint32_t name_space);	// Identify, into the buffer
	Command with_data(std::uint8_t operation, std::uint32_t name_space, std::uint32_t bytes);

	std::uintptr_t registers_;
	std::uint32_t size_;
	RingPair admin_;
	RingPair io_;
	std::uint8_t *buffer_ = nullptr;
	std::uint64_t *page_list_ = nullptr;
	std::uint32_t entries_ = 0;
	std::uint32_t most_bytes_ = MOST_BYTES;
	std::uint32_t namespaces_ = 0;
	bool is_dead_ = false;	// it couldn't be started again
	char model_[40] = {};
	std::uint32_t model_length_ = 0;
	qos::SpinLock lock_;
};

} // namespace nvme
