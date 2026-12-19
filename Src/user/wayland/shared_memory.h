#pragma once

// The daemon's shared memory (qos/runtime/pages.h, Docs/SharedMemory.md):
// clients' pools (wl_shm_pool) mapped read-only, and blocks of its own that
// clients map (the keymap). A block is mapped whole; it arrives as a token
// beside the bytes of a local socket (fs::Passed, connections.h).

#include "seams.h"

#include "qos/modules/fs.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace wayland::daemon {

// Where blocks are mapped: after the program's image, below where
// MAP_PAGES' range ends (the heap is above it)
class Places {
public:
	// The start of pages free pages; 0 if there is no room
	std::uintptr_t take(std::uint32_t pages);
	void give_back(std::uintptr_t start);

private:
	struct Range {
		std::uintptr_t start;
		std::uintptr_t end;
	};
	std::vector<Range> taken_;	// in address order
};

// A client's pool: its block, mapped here with the read-only token it gave
class SharedPool final : public server::PoolMemory {
public:
	// The block of token (pages, as the client says) as a pool of size
	// bytes; nullptr if it can't be mapped (not a token, the wrong size,
	// claimed by another program, no room) or size doesn't fit in it
	static std::unique_ptr<SharedPool> map(Places &places, std::uint32_t token, std::uint32_t pages, std::uint32_t size);
	~SharedPool() override;
	SharedPool(const SharedPool &) = delete;
	SharedPool &operator=(const SharedPool &) = delete;

	[[nodiscard]] bool read(std::uint64_t offset, std::span<std::byte> into) override;
	// The client grew its block first: the larger one is mapped somewhere
	// new before the old mapping goes
	[[nodiscard]] bool grow(std::uint32_t size) override;

private:
	SharedPool(Places &places, const std::uint32_t token, const std::uintptr_t start, const std::uint32_t pages,
		const std::uint32_t size)
		: places_{places}, token_{token}, start_{start}, pages_{pages}, size_{size}
	{
	}

	Places &places_;
	std::uint32_t token_;
	std::uintptr_t start_;
	std::uint32_t pages_;
	std::uint32_t size_;
};

// Bytes in a block of the daemon's, which clients map read-only
class SharedCopy {
public:
	// nullptr if no block can be made or mapped
	static std::unique_ptr<SharedCopy> make(Places &places, std::span<const std::byte> bytes);
	~SharedCopy();
	SharedCopy(const SharedCopy &) = delete;
	SharedCopy &operator=(const SharedCopy &) = delete;

	bool holds(std::span<const std::byte> bytes) const;
	// What one client gets: a read-only token of its own; nullopt if none can be made
	std::optional<fs::Passed> pass() const;

private:
	SharedCopy(Places &places, const std::uint32_t token, const std::uintptr_t start, const std::uint32_t pages,
		const std::size_t size)
		: places_{places}, token_{token}, start_{start}, pages_{pages}, size_{size}
	{
	}

	Places &places_;
	std::uint32_t token_;
	std::uintptr_t start_;
	std::uint32_t pages_;
	std::size_t size_;
};

// The daemon's copies, one per different content (every keyboard gets the
// same keymap)
class SharedCopies {
public:
	explicit SharedCopies(Places &places) : places_{places} {}
	// The copy of bytes, made the first time; nullptr if it can't be made
	const SharedCopy *copy_of(std::span<const std::byte> bytes);

private:
	Places &places_;
	std::vector<std::unique_ptr<SharedCopy>> copies_;
};

} // namespace wayland::daemon
