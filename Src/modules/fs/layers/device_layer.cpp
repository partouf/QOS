// The device layer (device_layer.h): a fixed table of devices, each a
// read and a write, without state, and those other modules add (add_device). Random bytes, for urandom and
// random alike (as on Linux since 5.6, once seeded), come from QKernel's
// module randomness (Docs/Random.md): a ChaCha20 generator seeded from the
// TSC's jitter against the HPET and RDSEED/RDRAND where there are.
#include "layers/device_layer.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/randomness.h"

#include <algorithm>
#include <cstdint>
#include <limits>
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

// Those of other modules, in the order they came. No member initialisers:
// zero, in .bss
constexpr std::uint32_t MOST_NAME = 15;
using Write = std::uint32_t (*)(std::uint32_t offset, const char *data, std::uint32_t size);
struct Added {
	char name[MOST_NAME];
	std::uint32_t name_length;
	Write write;

	std::string_view name_view() const { return {name, name_length}; }
};
Added added[MOST_DEVICES];
std::uint32_t added_count;	// only grows, after its entry is filled (atomically)
constinit qos::SpinLock added_lock;

std::uint32_t count_of_added() { return __atomic_load_n(&added_count, __ATOMIC_ACQUIRE); }

// nullptr if there is none of that name
const Added *added_named(const std::string_view name)
{
	for (std::uint32_t i = 0; i < count_of_added(); ++i) {
		if (added[i].name_view() == name) {
			return &added[i];
		}
	}
	return nullptr;
}

class DeviceLayer final : public Layer {
public:
	constexpr DeviceLayer() = default;

	bool status(std::uint32_t, const std::string_view path, Listed &entry) override
	{
		if (path.empty()) {
			entry = entry_named({}, Type::DIRECTORY, NO_SIZE);
			return true;
		}
		if (device_named(path) == Device::NONE && added_named(path) == nullptr) {
			return false;
		}
		entry = entry_named(path, Type::DEVICE, 0);
		return true;
	}

	std::uint32_t read(std::uint32_t, const std::string_view path, std::uint64_t, const std::span<char> buffer) override
	{
		switch (device_named(path)) {
		case Device::NULL_DEVICE:
			return 0;
		case Device::ZERO:
			memset(buffer.data(), 0, buffer.size());
			return static_cast<std::uint32_t>(buffer.size());
		case Device::URANDOM:
		case Device::RANDOM:
			return randomness::fill(buffer) ? static_cast<std::uint32_t>(buffer.size()) : FAILED;
		case Device::NONE:
			break;
		}
		return added_named(path) != nullptr ? 0 : FAILED;
	}

	std::uint32_t write(std::uint32_t, const std::string_view path, const std::uint64_t offset,
		const std::span<const char> data) override
	{
		if (const auto *const device = added_named(path)) {
			if (offset > std::numeric_limits<std::uint32_t>::max()) {
				return FAILED;
			}
			return device->write(static_cast<std::uint32_t>(offset), data.data(), static_cast<std::uint32_t>(data.size()));
		}
		return device_named(path) == Device::NONE ? FAILED : static_cast<std::uint32_t>(data.size());
	}

	bool create(std::uint32_t, std::string_view) override { return false; }
	bool make_directory(std::uint32_t, std::string_view) override { return false; }
	bool remove(std::uint32_t, std::string_view) override { return false; }
	bool rename(std::uint32_t, std::string_view, std::string_view) override { return false; }

	bool entry(std::uint32_t, const std::string_view directory, const std::uint32_t index, Listed &entry) override
	{
		if (!directory.empty() || index >= std::size(DEVICES) + count_of_added()) {
			return false;
		}
		entry = entry_named(index < std::size(DEVICES) ? DEVICES[index].name : added[index - std::size(DEVICES)].name_view(),
			Type::DEVICE, 0);
		return true;
	}

	std::uint32_t target(std::uint32_t, std::string_view, std::span<char>) override { return FAILED; }
	bool attach(std::uint32_t) override { return true; }
	bool truncate(std::uint32_t, std::string_view, std::uint64_t) override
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

bool add_device(const std::string_view name, const std::uintptr_t write)
{
	namespace detail = devices::detail;
	const qos::SpinLock::Hold hold{detail::added_lock};
	const auto count = detail::count_of_added();
	if (name.empty() || name.size() > detail::MOST_NAME || write == 0 || count == MOST_DEVICES
		|| detail::device_named(name) != detail::Device::NONE || detail::added_named(name) != nullptr) {
		return false;
	}
	auto &device = detail::added[count];
	memcpy(device.name, name.data(), name.size());
	device.name_length = static_cast<std::uint32_t>(name.size());
	device.write = reinterpret_cast<detail::Write>(write);
	__atomic_store_n(&detail::added_count, count + 1, __ATOMIC_RELEASE);
	return true;
}

Layer &device_layer()
{
	return devices::detail::layer;
}

} // namespace fs::layers
