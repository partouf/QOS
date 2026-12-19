#pragma once

// wl_shm, wl_shm_pool, wl_buffer: buffers in memory the client shares
// (seams.h's PoolMemory). A buffer keeps its pool's memory as long as it
// lives, also after the pool is destroyed, as the protocol says.

#include "protocol.h"
#include "seams.h"
#include "server.h"

#include <memory>

namespace wayland::server {

class Client;

class Buffer final : public protocol::wl_buffer::RequestHandler {
public:
	struct Layout {
		std::uint32_t offset;
		std::uint32_t width;
		std::uint32_t height;
		std::uint32_t stride;
		protocol::wl_shm::Format format;
	};

	Buffer(std::shared_ptr<PoolMemory> memory, const Layout &layout);

	const Layout &layout() const { return layout_; }

	// rows of the buffer into content (as large as the buffer), as
	// 0x00RRGGBB; false if the pool's memory can't be read
	[[nodiscard]] bool copy_rows(Rows rows, Content &content) const;

protected:
	void destroy(wire::ObjectId) override {}

private:
	std::shared_ptr<PoolMemory> memory_;
	Layout layout_;
};

} // namespace wayland::server
