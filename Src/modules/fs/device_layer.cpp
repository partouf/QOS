// The device layer (device_layer.h): a fixed table of devices, each a
// read and a write; no state, so no lock. Random bytes, for urandom and
// random alike (as on Linux since 5.6, once seeded), come from QKernel's
// module randomness (Docs/Random.md): a ChaCha20 generator seeded from the
// TSC's jitter against the HPET and RDSEED/RDRAND where there are.
#include "device_layer.h"

#include "qos/memory.h"
#include "qos/modules/randomness.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string_view>

namespace fs::layers::devices::detail {

using namespace std::literals;

enum class Device {
	NONE,
	NULL_DEVICE,	// reads nothing, takes every write
	ZERO,		// reads zeroes, takes every write
	URANDOM,	// reads random bytes, takes writes and drops them
	RANDOM,		// the same
};

struct Named {
	std::string_view name;
	Device device;
};

constexpr Named DEVICES[] = {
	{"null"sv, Device::NULL_DEVICE},
	{"zero"sv, Device::ZERO},
	{"urandom"sv, Device::URANDOM},
	{"random"sv, Device::RANDOM},
};

Device device_named(const std::string_view name)
{
	const auto found = std::ranges::find(DEVICES, name, &Named::name);
	return found == std::end(DEVICES) ? Device::NONE : found->device;
}

class DeviceLayer final : public Layer {
public:
	constexpr DeviceLayer() = default;

	bool status(std::uint32_t, const std::string_view path, Entry &entry) override
	{
		if (path.empty()) {
			entry = entry_named({}, Type::DIRECTORY, NO_SIZE);
			return true;
		}
		if (device_named(path) == Device::NONE) {
			return false;
		}
		entry = entry_named(path, Type::DEVICE, 0);
		return true;
	}

	std::uint32_t read(std::uint32_t, const std::string_view path, std::uint32_t, const std::span<char> buffer) override
	{
		switch (device_named(path)) {
		case Device::NULL_DEVICE:
			return 0;
		case Device::ZERO:
			memset(buffer.data(), 0, buffer.size());
			return static_cast<std::uint32_t>(buffer.size());
		case Device::URANDOM:
		case Device::RANDOM:
			return randomness::fill(buffer) ? static_cast<std::uint32_t>(buffer.size()) : NO_SIZE;
		case Device::NONE:
			break;
		}
		return NO_SIZE;
	}

	std::uint32_t write(std::uint32_t, const std::string_view path, std::uint32_t, const std::span<const char> data) override
	{
		return device_named(path) == Device::NONE ? NO_SIZE : static_cast<std::uint32_t>(data.size());
	}

	bool create(std::uint32_t, std::string_view) override { return false; }
	bool make_directory(std::uint32_t, std::string_view) override { return false; }
	bool remove(std::uint32_t, std::string_view) override { return false; }
	bool rename(std::uint32_t, std::string_view, std::string_view) override { return false; }

	bool entry(std::uint32_t, const std::string_view directory, const std::uint32_t index, Entry &entry) override
	{
		if (!directory.empty() || index >= std::size(DEVICES)) {
			return false;
		}
		entry = entry_named(DEVICES[index].name, Type::DEVICE, 0);
		return true;
	}

	std::uint32_t target(std::uint32_t, std::string_view, std::span<char>) override { return NO_SIZE; }
	bool attach(std::uint32_t) override { return true; }
	bool truncate(std::uint32_t, std::string_view, std::uint32_t) override
	{
		return false;	// stores nothing
	}

	bool set_flags(const std::uint32_t program, const std::string_view path, const std::uint32_t flags) override
	{
		return same_flags(*this, program, path, flags);	// keeps none
	}

	bool space(std::uint32_t, Space &space) override
	{
		space = Space{VolumeKind::DEVICES, 1, 0, 0};	// nothing stored
		return true;
	}

	void forget(std::uint32_t) override {}
};

constinit DeviceLayer layer;

} // namespace fs::layers::devices::detail

namespace fs::layers {

Layer &device_layer()
{
	return devices::detail::layer;
}

} // namespace fs::layers
