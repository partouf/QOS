// The loopback device (see loopback.h)
#include "link/loopback.h"

#include "qos/modules/netdev.h"
#include "qos/net/network_device.h"
#include "qos/spinlock.h"

#include <cstddef>
#include <cstring>
#include <new>
#include <span>

namespace netstack::loopback::detail {

constexpr std::string_view DRIVER = "loopback";

struct QueuedFrame {
	std::uint32_t size;
	std::byte bytes[qos::net::MAX_FRAME];
};

class Loopback final : public qos::net::NetworkDevice {
public:
	explicit Loopback(const FrameSent frame_sent) : frame_sent_{frame_sent} {}

	qos::net::MacAddress mac_address() const override { return {}; }
	bool is_link_up() const override { return true; }
	bool is_polled() const override { return false; }

	bool send(const std::span<const std::byte> frame) override
	{
		if (frame.size() < qos::net::HEADER_SIZE || frame.size() > qos::net::MAX_FRAME) {
			return false;
		}
		{
			const qos::SpinLock::Hold hold{lock_};
			if (count_ == QUEUED_FRAMES) {
				return false;
			}
			auto &queued = frames_[(first_ + count_) % QUEUED_FRAMES];
			queued.size = static_cast<std::uint32_t>(frame.size());
			std::memcpy(queued.bytes, frame.data(), frame.size());
			++count_;
		}
		frame_sent_();
		return true;
	}

	std::uint32_t receive(const std::span<std::byte> buffer) override
	{
		const qos::SpinLock::Hold hold{lock_};
		if (count_ == 0) {
			return 0;
		}
		const auto &oldest = frames_[first_];
		first_ = (first_ + 1) % QUEUED_FRAMES;
		--count_;
		if (oldest.size > buffer.size()) {
			return 0;	// dropped: doesn't fit
		}
		std::memcpy(buffer.data(), oldest.bytes, oldest.size);
		return oldest.size;
	}

private:
	FrameSent frame_sent_;
	QueuedFrame frames_[QUEUED_FRAMES];
	std::uint32_t first_ = 0;
	std::uint32_t count_ = 0;
	mutable qos::SpinLock lock_;	// frames_, first_, count_
};

} // namespace netstack::loopback::detail

namespace netstack::loopback {

bool add(const FrameSent frame_sent)
{
	auto *device = new (std::nothrow) detail::Loopback{frame_sent};
	if (device == nullptr) {
		return false;
	}
	if (!netdev::add(detail::DRIVER, 0, reinterpret_cast<std::uintptr_t>(static_cast<qos::net::NetworkDevice *>(device)))) {
		delete device;
		return false;
	}
	return true;
}

} // namespace netstack::loopback
