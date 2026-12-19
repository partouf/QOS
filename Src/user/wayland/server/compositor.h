#pragma once

// wl_compositor, wl_surface, wl_region. A surface's requests change its
// pending state; commit makes it current: the buffer's damaged rows are
// copied into the surface's own content, and the buffer released at once,
// so the client may draw in it again. What the surface is for (its role,
// xdg_shell.cpp) hears of every commit.

#include "protocol.h"
#include "server.h"

#include <vector>

namespace wayland::server {

class Client;

// What a surface is for: a window (xdg_toplevel), later others
class SurfaceRole {
public:
	virtual ~SurfaceRole() = default;
	// Whether a buffer may be committed now; if not, the role posted the error
	virtual bool allows_buffer() = 0;
	// After a commit: rows of the content are new (none: only state changed)
	virtual void committed(Rows changed) = 0;
	// The surface was destroyed (before its role, which is the client's mistake)
	virtual void surface_gone() = 0;
};

class Surface final : public protocol::wl_surface::RequestHandler {
public:
	Surface(Client &client, wire::ObjectId id);
	~Surface() override;

	wire::ObjectId id() const { return id_; }
	const Content &content() const { return content_; }
	bool has_role() const { return role_ != nullptr || had_role_; }
	// The role goes with its object; the surface keeps that it had one
	void set_role(SurfaceRole *role);

protected:
	void destroy(wire::ObjectId) override {}
	void attach(wire::ObjectId self, wire::ObjectId buffer, std::int32_t x, std::int32_t y) override;
	void damage(wire::ObjectId self, std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height) override;
	void frame(wire::ObjectId self, wire::ObjectId callback) override;
	void set_opaque_region(wire::ObjectId, wire::ObjectId) override {}
	void set_input_region(wire::ObjectId, wire::ObjectId) override {}
	void commit(wire::ObjectId self) override;
	void set_buffer_transform(wire::ObjectId self, protocol::wl_output::Transform transform) override;
	void set_buffer_scale(wire::ObjectId self, std::int32_t scale) override;
	void damage_buffer(wire::ObjectId self, std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height) override;
	void offset(wire::ObjectId, std::int32_t, std::int32_t) override {}

private:
	struct Pending {
		bool is_attached;
		wire::ObjectId buffer;	// NONE: take the content away
		Rows damaged;
		std::vector<wire::ObjectId> frame_callbacks;
	};

	void add_damage(std::int32_t y, std::int32_t height);
	// The pending buffer into content_; the rows that changed
	Rows take_buffer();

	Client &client_;
	wire::ObjectId id_;
	Content content_;
	Pending pending_;
	SurfaceRole *role_ = nullptr;
	bool had_role_ = false;
};

} // namespace wayland::server
