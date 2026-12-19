// xdg-shell: xdg_wm_base, xdg_positioner, xdg_surface, xdg_toplevel, and
// xdg_popup refused at once (objects.h). A toplevel is a window: after the
// surface's first commit the server places it and configures it; a buffer
// only once the client acknowledged a configure.

#include "client.h"
#include "compositor.h"
#include "objects.h"
#include "server.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace wayland::server::detail {

namespace protocol = wayland::protocol;

template <typename Error>
std::uint32_t code(const Error error)
{
	return static_cast<std::uint32_t>(error);
}

// Popups (menus) need overlap; for now each is dismissed at once
class Popup final : public protocol::xdg_popup::RequestHandler {
protected:
	void destroy(wire::ObjectId) override {}
	void grab(wire::ObjectId, wire::ObjectId, std::uint32_t) override {}
	void reposition(wire::ObjectId, wire::ObjectId, std::uint32_t) override {}
};

// Only popups use it
class Positioner final : public protocol::xdg_positioner::RequestHandler {
protected:
	void destroy(wire::ObjectId) override {}
	void set_size(wire::ObjectId, std::int32_t, std::int32_t) override {}
	void set_anchor_rect(wire::ObjectId, std::int32_t, std::int32_t, std::int32_t, std::int32_t) override {}
	void set_anchor(wire::ObjectId, protocol::xdg_positioner::Anchor) override {}
	void set_gravity(wire::ObjectId, protocol::xdg_positioner::Gravity) override {}
	void set_constraint_adjustment(wire::ObjectId, std::uint32_t) override {}
	void set_offset(wire::ObjectId, std::int32_t, std::int32_t) override {}
	void set_reactive(wire::ObjectId) override {}
	void set_parent_size(wire::ObjectId, std::int32_t, std::int32_t) override {}
	void set_parent_configure(wire::ObjectId, std::uint32_t) override {}
};

class Toplevel;

class XdgSurface final : public protocol::xdg_surface::RequestHandler, public SurfaceRole {
public:
	XdgSurface(Client &client, wire::ObjectId id, Surface &surface);
	~XdgSurface() override;

	Client &client() { return client_; }
	wire::ObjectId id() const { return id_; }
	Surface *surface() { return surface_; }
	void toplevel_gone() { toplevel_ = nullptr; }
	// A configure sent: the serial to be acknowledged
	std::uint32_t configured();

	bool allows_buffer() override;
	void committed(Rows changed) override;
	void surface_gone() override;

protected:
	void destroy(wire::ObjectId) override {}
	void get_toplevel(wire::ObjectId self, wire::ObjectId id) override;
	void get_popup(wire::ObjectId self, wire::ObjectId id, wire::ObjectId parent, wire::ObjectId positioner) override;
	void set_window_geometry(wire::ObjectId self, std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height) override;
	void ack_configure(wire::ObjectId self, std::uint32_t serial) override;

private:
	Client &client_;
	wire::ObjectId id_;
	Surface *surface_;
	Toplevel *toplevel_ = nullptr;
	bool has_popup_ = false;
	std::uint32_t last_sent_ = 0;	// serial of the newest configure
	bool is_acknowledged_ = false;
};

class Toplevel final : public protocol::xdg_toplevel::RequestHandler, public Window {
public:
	Toplevel(XdgSurface &xdg_surface, wire::ObjectId id);
	~Toplevel() override;

	// The surface's first commit: the server places it
	void show();
	void surface_gone();
	void committed(Rows changed);

	void configure(Size size, bool is_focused) override;
	const Content &content() const override;
	Client &client() override { return client_; }
	wire::ObjectId surface() const override;

protected:
	void destroy(wire::ObjectId) override {}
	void set_parent(wire::ObjectId, wire::ObjectId) override {}
	void set_title(wire::ObjectId, const std::string_view title) override { title_ = title; }
	void set_app_id(wire::ObjectId, const std::string_view app_id) override { app_id_ = app_id; }
	void show_window_menu(wire::ObjectId, wire::ObjectId, std::uint32_t, std::int32_t, std::int32_t) override {}
	void move(wire::ObjectId, wire::ObjectId, std::uint32_t) override {}
	void resize(wire::ObjectId, wire::ObjectId, std::uint32_t, protocol::xdg_toplevel::ResizeEdge) override {}
	void set_max_size(wire::ObjectId self, std::int32_t width, std::int32_t height) override;
	void set_min_size(wire::ObjectId self, std::int32_t width, std::int32_t height) override;
	void set_maximized(wire::ObjectId) override {}
	void unset_maximized(wire::ObjectId) override {}
	void set_fullscreen(wire::ObjectId, wire::ObjectId) override {}
	void unset_fullscreen(wire::ObjectId) override {}
	void set_minimized(wire::ObjectId) override {}

private:
	Client &client_;
	XdgSurface *xdg_surface_;
	wire::ObjectId id_;
	std::uint32_t version_;
	std::string title_;
	std::string app_id_;
	bool is_shown_ = false;
	bool has_sent_capabilities_ = false;
};

class WmBase final : public protocol::xdg_wm_base::RequestHandler {
public:
	explicit WmBase(Client &client) : client_{client} {}

protected:
	void destroy(wire::ObjectId) override {}

	void create_positioner(const wire::ObjectId self, const wire::ObjectId id) override
	{
		static_cast<void>(client_.add(id, protocol::xdg_positioner::interface, client_.version_of(self), std::make_unique<Positioner>()));
	}

	void get_xdg_surface(const wire::ObjectId self, const wire::ObjectId id, const wire::ObjectId surface_id) override
	{
		auto *const surface = client_.find<Surface>(surface_id, protocol::wl_surface::interface);
		if (surface == nullptr || surface->has_role()) {
			client_.post_error(self, code(protocol::xdg_wm_base::Error::ROLE), "a surface with a role already");
			return;
		}
		if (surface->content().size.width != 0) {
			client_.post_error(self, code(protocol::xdg_wm_base::Error::INVALID_SURFACE_STATE), "a surface with a buffer already");
			return;
		}
		static_cast<void>(client_.add(id, protocol::xdg_surface::interface, client_.version_of(self),
			std::make_unique<XdgSurface>(client_, id, *surface)));
	}

	void pong(wire::ObjectId, std::uint32_t) override {}

private:
	Client &client_;
};

XdgSurface::XdgSurface(Client &client, const wire::ObjectId id, Surface &surface) : client_{client}, id_{id}, surface_{&surface}
{
	surface.set_role(this);
}

XdgSurface::~XdgSurface()
{
	if (toplevel_ != nullptr) {
		toplevel_->surface_gone();
	}
	if (surface_ != nullptr) {
		surface_->set_role(nullptr);
	}
}

std::uint32_t XdgSurface::configured()
{
	last_sent_ = client_.server().next_serial();
	if (!protocol::xdg_surface::events::configure(client_.output(), id_, last_sent_)) {
		client_.lost_event();
	}
	return last_sent_;
}

bool XdgSurface::allows_buffer()
{
	if (!is_acknowledged_) {
		client_.post_error(id_, code(protocol::xdg_surface::Error::UNCONFIGURED_BUFFER), "a buffer before a configure was acknowledged");
		return false;
	}
	return true;
}

void XdgSurface::committed(const Rows changed)
{
	if (toplevel_ == nullptr && !has_popup_) {
		client_.post_error(id_, code(protocol::xdg_surface::Error::NOT_CONSTRUCTED), "a commit before get_toplevel");
		return;
	}
	if (toplevel_ != nullptr) {
		toplevel_->committed(changed);
	}
}

void XdgSurface::surface_gone()
{
	if (toplevel_ != nullptr) {
		toplevel_->surface_gone();
	}
	surface_ = nullptr;
}

void XdgSurface::get_toplevel(const wire::ObjectId self, const wire::ObjectId id)
{
	if (toplevel_ != nullptr || has_popup_) {
		client_.post_error(self, code(protocol::xdg_surface::Error::ALREADY_CONSTRUCTED), "a role already");
		return;
	}
	auto toplevel = std::make_unique<Toplevel>(*this, id);
	auto *const made = toplevel.get();
	if (client_.add(id, protocol::xdg_toplevel::interface, client_.version_of(self), std::move(toplevel))) {
		toplevel_ = made;
	}
}

void XdgSurface::get_popup(const wire::ObjectId self, const wire::ObjectId id, wire::ObjectId, wire::ObjectId)
{
	if (toplevel_ != nullptr || has_popup_) {
		client_.post_error(self, code(protocol::xdg_surface::Error::ALREADY_CONSTRUCTED), "a role already");
		return;
	}
	if (!client_.add(id, protocol::xdg_popup::interface, client_.version_of(self), std::make_unique<Popup>())) {
		return;
	}
	has_popup_ = true;
	if (!protocol::xdg_popup::events::popup_done(client_.output(), id)) {
		client_.lost_event();
	}
}

void XdgSurface::set_window_geometry(const wire::ObjectId self, std::int32_t, std::int32_t, const std::int32_t width, const std::int32_t height)
{
	if (width <= 0 || height <= 0) {
		client_.post_error(self, code(protocol::xdg_surface::Error::INVALID_SIZE), "a window geometry of no size");
	}
}

void XdgSurface::ack_configure(const wire::ObjectId self, const std::uint32_t serial)
{
	if (last_sent_ == 0 || serial > last_sent_) {
		client_.post_error(self, code(protocol::xdg_surface::Error::INVALID_SERIAL), "a configure that wasn't sent");
		return;
	}
	is_acknowledged_ = true;
}

Toplevel::Toplevel(XdgSurface &xdg_surface, const wire::ObjectId id)
	: client_{xdg_surface.client()}, xdg_surface_{&xdg_surface}, id_{id}, version_{xdg_surface.client().version_of(xdg_surface.id())}
{
}

Toplevel::~Toplevel()
{
	if (is_shown_) {
		client_.server().remove_window(*this);
	}
	if (xdg_surface_ != nullptr) {
		xdg_surface_->toplevel_gone();
	}
}

void Toplevel::show()
{
	is_shown_ = true;
	client_.server().add_window(*this);
}

void Toplevel::surface_gone()
{
	if (is_shown_) {
		client_.server().remove_window(*this);
		is_shown_ = false;
	}
	xdg_surface_ = nullptr;
}

void Toplevel::committed(const Rows changed)
{
	if (!is_shown_) {
		show();	// the first commit: placed and configured
		return;
	}
	if (changed.first < changed.end) {
		client_.server().window_changed(*this, changed);
	}
}

void Toplevel::configure(const Size size, const bool is_focused)
{
	if (xdg_surface_ == nullptr) {
		return;
	}
	constexpr std::uint32_t WM_CAPABILITIES_SINCE = 5;
	if (!has_sent_capabilities_ && version_ >= WM_CAPABILITIES_SINCE) {
		has_sent_capabilities_ = true;	// none: no maximizing, fullscreen, minimizing or window menu
		if (!protocol::xdg_toplevel::events::wm_capabilities(client_.output(), id_, {})) {
			client_.lost_event();
		}
	}
	std::vector<protocol::xdg_toplevel::State> states;
	if (is_focused) {
		states.push_back(protocol::xdg_toplevel::State::ACTIVATED);
	}
	constexpr std::uint32_t TILED_SINCE = 2;
	if (version_ >= TILED_SINCE) {
		states.insert(states.end(), {protocol::xdg_toplevel::State::TILED_LEFT, protocol::xdg_toplevel::State::TILED_RIGHT,
			protocol::xdg_toplevel::State::TILED_TOP, protocol::xdg_toplevel::State::TILED_BOTTOM});
	}
	if (!protocol::xdg_toplevel::events::configure(client_.output(), id_, static_cast<std::int32_t>(size.width),
			static_cast<std::int32_t>(size.height), std::as_bytes(std::span{states}))) {
		client_.lost_event();
	}
	static_cast<void>(xdg_surface_->configured());
}

const Content &Toplevel::content() const
{
	static const Content none{};
	auto *const surface = xdg_surface_ != nullptr ? xdg_surface_->surface() : nullptr;
	return surface != nullptr ? surface->content() : none;
}

wire::ObjectId Toplevel::surface() const
{
	auto *const surface = xdg_surface_ != nullptr ? xdg_surface_->surface() : nullptr;
	return surface != nullptr ? surface->id() : wire::ObjectId::NONE;
}

void Toplevel::set_max_size(const wire::ObjectId self, const std::int32_t width, const std::int32_t height)
{
	if (width < 0 || height < 0) {
		client_.post_error(self, code(protocol::xdg_toplevel::Error::INVALID_SIZE), "a negative size");
	}
}

void Toplevel::set_min_size(const wire::ObjectId self, const std::int32_t width, const std::int32_t height)
{
	if (width < 0 || height < 0) {
		client_.post_error(self, code(protocol::xdg_toplevel::Error::INVALID_SIZE), "a negative size");
	}
}

} // namespace wayland::server::detail

namespace wayland::server {

void bind_wm_base(Client &client, const wire::ObjectId id, const std::uint32_t version)
{
	static_cast<void>(client.add(id, protocol::xdg_wm_base::interface, version, std::make_unique<detail::WmBase>(client)));
}

} // namespace wayland::server
