// wl_shm, wl_shm_pool, wl_buffer (shm.h)

#include "shm.h"

#include "client.h"
#include "objects.h"

#include <cstring>
#include <vector>

namespace wayland::server::detail {

namespace protocol = wayland::protocol;

constexpr std::uint32_t PIXEL_BYTES = 4;
constexpr std::uint32_t NO_ALPHA = 0x00FFFFFF;

bool is_supported(const protocol::wl_shm::Format format)
{
	return format == protocol::wl_shm::Format::ARGB8888 || format == protocol::wl_shm::Format::XRGB8888;
}

void post_shm_error(Client &client, const wire::ObjectId object, const protocol::wl_shm::Error error, const std::string_view message)
{
	client.post_error(object, static_cast<std::uint32_t>(error), message);
}

class Pool final : public protocol::wl_shm_pool::RequestHandler {
public:
	Pool(Client &client, std::shared_ptr<PoolMemory> memory, const std::uint32_t size)
		: client_{client}, memory_{std::move(memory)}, size_{size}
	{
	}

protected:
	void create_buffer(const wire::ObjectId self, const wire::ObjectId id, const std::int32_t offset, const std::int32_t width,
		const std::int32_t height, const std::int32_t stride, const protocol::wl_shm::Format format) override
	{
		if (!is_supported(format)) {
			post_shm_error(client_, self, protocol::wl_shm::Error::INVALID_FORMAT, "a format not offered");
			return;
		}
		const auto end = static_cast<std::int64_t>(offset) + static_cast<std::int64_t>(stride) * height;
		if (offset < 0 || width <= 0 || height <= 0 || stride < static_cast<std::int64_t>(width) * PIXEL_BYTES || end > size_) {
			post_shm_error(client_, self, protocol::wl_shm::Error::INVALID_STRIDE, "a buffer outside its pool");
			return;
		}
		const Buffer::Layout layout{
			.offset = static_cast<std::uint32_t>(offset),
			.width = static_cast<std::uint32_t>(width),
			.height = static_cast<std::uint32_t>(height),
			.stride = static_cast<std::uint32_t>(stride),
			.format = format,
		};
		static_cast<void>(client_.add(id, protocol::wl_buffer::interface, 1, std::make_unique<Buffer>(memory_, layout)));
	}

	void destroy(wire::ObjectId) override {}

	void resize(const wire::ObjectId self, const std::int32_t size) override
	{
		if (size < 0 || static_cast<std::uint32_t>(size) < size_) {
			post_shm_error(client_, self, protocol::wl_shm::Error::INVALID_STRIDE, "a pool can't shrink");
			return;
		}
		if (!memory_->grow(static_cast<std::uint32_t>(size))) {
			post_shm_error(client_, self, protocol::wl_shm::Error::INVALID_FD, "the pool can't grow");
			return;
		}
		size_ = static_cast<std::uint32_t>(size);
	}

private:
	Client &client_;
	std::shared_ptr<PoolMemory> memory_;
	std::uint32_t size_;
};

class Shm final : public protocol::wl_shm::RequestHandler {
public:
	explicit Shm(Client &client) : client_{client} {}

protected:
	void create_pool(const wire::ObjectId self, const wire::ObjectId id, const wire::Handle fd, const std::int32_t size) override
	{
		if (size <= 0) {
			client_.handles().drop(fd);
			post_shm_error(client_, self, protocol::wl_shm::Error::INVALID_STRIDE, "a pool of no size");
			return;
		}
		std::shared_ptr<PoolMemory> memory = client_.handles().open_pool(fd, static_cast<std::uint32_t>(size));
		if (!memory) {
			post_shm_error(client_, self, protocol::wl_shm::Error::INVALID_FD, "a pool that can't be read");
			return;
		}
		static_cast<void>(client_.add(id, protocol::wl_shm_pool::interface, client_.version_of(self),
			std::make_unique<Pool>(client_, std::move(memory), static_cast<std::uint32_t>(size))));
	}

private:
	Client &client_;
};

} // namespace wayland::server::detail

namespace wayland::server {

Buffer::Buffer(std::shared_ptr<PoolMemory> memory, const Layout &layout) : memory_{std::move(memory)}, layout_{layout} {}

bool Buffer::copy_rows(const Rows rows, Content &content) const
{
	std::vector<std::byte> row(static_cast<std::size_t>(layout_.width) * detail::PIXEL_BYTES);
	for (auto y = rows.first; y < rows.end && y < layout_.height; ++y) {
		if (!memory_->read(layout_.offset + static_cast<std::uint64_t>(y) * layout_.stride, row)) {
			return false;
		}
		auto *const into = content.pixels.data() + static_cast<std::size_t>(y) * content.size.width;
		std::memcpy(into, row.data(), row.size());
		// ARGB's is premultiplied: without its alpha it is the pixel over black
		for (std::uint32_t x = 0; x < layout_.width; ++x) {
			into[x] &= detail::NO_ALPHA;
		}
	}
	return true;
}

void bind_shm(Client &client, const wire::ObjectId id, const std::uint32_t version)
{
	if (!client.add(id, protocol::wl_shm::interface, version, std::make_unique<detail::Shm>(client))) {
		return;
	}
	for (const auto format : {protocol::wl_shm::Format::ARGB8888, protocol::wl_shm::Format::XRGB8888}) {
		if (!protocol::wl_shm::events::format(client.output(), id, format)) {
			client.lost_event();
		}
	}
}

} // namespace wayland::server
