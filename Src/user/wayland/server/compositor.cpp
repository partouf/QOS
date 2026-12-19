// wl_compositor, wl_surface, wl_region (compositor.h)

#include "compositor.h"

#include "client.h"
#include "objects.h"
#include "shm.h"

#include <algorithm>
#include <memory>

namespace wayland::server::detail {

namespace protocol = wayland::protocol;

// Regions only matter for input and for skipping what is hidden; with no
// pointer and no overlap neither is used yet
class Region final : public protocol::wl_region::RequestHandler {
protected:
	void destroy(wire::ObjectId) override {}
	void add(wire::ObjectId, std::int32_t, std::int32_t, std::int32_t, std::int32_t) override {}
	void subtract(wire::ObjectId, std::int32_t, std::int32_t, std::int32_t, std::int32_t) override {}
};

class Compositor final : public protocol::wl_compositor::RequestHandler {
public:
	explicit Compositor(Client &client) : client_{client} {}

protected:
	void create_surface(const wire::ObjectId self, const wire::ObjectId id) override
	{
		static_cast<void>(client_.add(id, protocol::wl_surface::interface, client_.version_of(self), std::make_unique<Surface>(client_, id)));
	}

	void create_region(const wire::ObjectId self, const wire::ObjectId id) override
	{
		static_cast<void>(client_.add(id, protocol::wl_region::interface, client_.version_of(self), std::make_unique<Region>()));
	}

private:
	Client &client_;
};

} // namespace wayland::server::detail

namespace wayland::server {

Surface::Surface(Client &client, const wire::ObjectId id)
	: client_{client}, id_{id}, content_{}, pending_{.is_attached = false, .buffer = wire::ObjectId::NONE, .damaged = {}, .frame_callbacks = {}}
{
}

Surface::~Surface()
{
	if (role_ != nullptr) {
		role_->surface_gone();
	}
}

void Surface::set_role(SurfaceRole *const role)
{
	role_ = role;
	had_role_ = had_role_ || role != nullptr;
}

void Surface::attach(const wire::ObjectId self, const wire::ObjectId buffer, const std::int32_t x, const std::int32_t y)
{
	if ((x != 0 || y != 0) && client_.version_of(self) >= 5) {
		client_.post_error(self, static_cast<std::uint32_t>(protocol::wl_surface::Error::INVALID_OFFSET), "attach with an offset");
		return;
	}
	pending_.is_attached = true;
	pending_.buffer = buffer;
}

void Surface::damage(wire::ObjectId, std::int32_t, const std::int32_t y, std::int32_t, const std::int32_t height)
{
	add_damage(y, height);	// scale 1, no transform: the surface's coordinates are the buffer's
}

void Surface::damage_buffer(wire::ObjectId, std::int32_t, const std::int32_t y, std::int32_t, const std::int32_t height)
{
	add_damage(y, height);
}

void Surface::frame(const wire::ObjectId self, const wire::ObjectId callback)
{
	if (add_callback(client_, callback, client_.version_of(self))) {
		pending_.frame_callbacks.push_back(callback);
	}
}

void Surface::set_buffer_transform(const wire::ObjectId self, const protocol::wl_output::Transform transform)
{
	if (transform != protocol::wl_output::Transform::NORMAL) {
		client_.post_error(self, static_cast<std::uint32_t>(protocol::wl_surface::Error::INVALID_TRANSFORM), "only the normal transform");
	}
}

void Surface::set_buffer_scale(const wire::ObjectId self, const std::int32_t scale)
{
	if (scale != 1) {
		client_.post_error(self, static_cast<std::uint32_t>(protocol::wl_surface::Error::INVALID_SCALE), "only scale 1");
	}
}

void Surface::commit(wire::ObjectId)
{
	for (const auto callback : pending_.frame_callbacks) {
		client_.server().add_frame_callback(client_, callback);
	}
	pending_.frame_callbacks.clear();
	Rows changed{};
	if (pending_.is_attached && pending_.buffer != wire::ObjectId::NONE && role_ != nullptr && !role_->allows_buffer()) {
		return;
	}
	if (pending_.is_attached) {
		changed = take_buffer();
	}
	pending_.is_attached = false;
	pending_.damaged = {};
	if (role_ != nullptr) {
		role_->committed(changed);
	}
}

void Surface::add_damage(const std::int32_t y, const std::int32_t height)
{
	if (height <= 0) {
		return;
	}
	const auto first = static_cast<std::uint32_t>(std::max(y, 0));
	const auto end = static_cast<std::uint32_t>(std::clamp(static_cast<std::int64_t>(y) + height, std::int64_t{0}, std::int64_t{0xFFFFFFFF}));
	pending_.damaged = pending_.damaged.first < pending_.damaged.end
		? Rows{std::min(pending_.damaged.first, first), std::max(pending_.damaged.end, end)}
		: Rows{first, end};
}

Rows Surface::take_buffer()
{
	if (pending_.buffer == wire::ObjectId::NONE) {
		const Rows all{0, content_.size.height};
		content_ = Content{};
		return all;
	}
	auto *const buffer = client_.find<Buffer>(pending_.buffer, protocol::wl_buffer::interface);
	if (buffer == nullptr) {
		return {};	// destroyed before the commit
	}
	const auto &layout = buffer->layout();
	Rows rows = pending_.damaged;
	if (content_.size.width != layout.width || content_.size.height != layout.height) {
		rows = {0, std::max(layout.height, content_.size.height)};
		content_.size = Size{layout.width, layout.height};
		content_.pixels.assign(static_cast<std::size_t>(layout.width) * layout.height, 0);
	}
	const Rows copied{std::min(rows.first, layout.height), std::min(rows.end, layout.height)};
	if (!buffer->copy_rows(copied, content_)) {
		client_.post_error(wire::ObjectId{1}, static_cast<std::uint32_t>(protocol::wl_display::Error::IMPLEMENTATION), "a pool that can't be read");
		return {};
	}
	if (!protocol::wl_buffer::events::release(client_.output(), pending_.buffer)) {
		client_.lost_event();
	}
	return rows;
}

void bind_compositor(Client &client, const wire::ObjectId id, const std::uint32_t version)
{
	static_cast<void>(client.add(id, protocol::wl_compositor::interface, version, std::make_unique<detail::Compositor>(client)));
}

} // namespace wayland::server
