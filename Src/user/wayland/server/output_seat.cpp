// wl_output (the one screen), wl_seat with a keyboard (objects.h). No
// pointer or touch yet: a client that asks anyway gets an object that never
// hears anything.

#include "client.h"
#include "objects.h"
#include "server.h"

#include <memory>

namespace wayland::server::detail {

namespace protocol = wayland::protocol;

constexpr std::int32_t REPEAT_RATE = 25;	// keys per second
constexpr std::int32_t REPEAT_DELAY = 600;	// milliseconds

class Output final : public protocol::wl_output::RequestHandler {
protected:
	void release(wire::ObjectId) override {}
};

class Keyboard final : public protocol::wl_keyboard::RequestHandler {
public:
	Keyboard(Client &client, const wire::ObjectId id) : client_{client}, id_{id} {}
	~Keyboard() override { client_.server().remove_keyboard(client_, id_); }

protected:
	void release(wire::ObjectId) override {}

private:
	Client &client_;
	wire::ObjectId id_;
};

class Pointer final : public protocol::wl_pointer::RequestHandler {
protected:
	void set_cursor(wire::ObjectId, std::uint32_t, wire::ObjectId, std::int32_t, std::int32_t) override {}
	void release(wire::ObjectId) override {}
};

class Touch final : public protocol::wl_touch::RequestHandler {
protected:
	void release(wire::ObjectId) override {}
};

class Seat final : public protocol::wl_seat::RequestHandler {
public:
	explicit Seat(Client &client) : client_{client} {}

protected:
	void get_pointer(const wire::ObjectId self, const wire::ObjectId id) override
	{
		static_cast<void>(client_.add(id, protocol::wl_pointer::interface, client_.version_of(self), std::make_unique<Pointer>()));
	}

	void get_keyboard(const wire::ObjectId self, const wire::ObjectId id) override
	{
		const auto version = client_.version_of(self);
		if (!client_.add(id, protocol::wl_keyboard::interface, version, std::make_unique<Keyboard>(client_, id))) {
			return;
		}
		auto &server = client_.server();
		bool is_written = true;
		if (const auto keymap = server.keymap(); !keymap.empty()) {
			const auto handle = client_.handles().share(keymap);
			if (!handle) {
				client_.post_error(wire::ObjectId{1}, static_cast<std::uint32_t>(protocol::wl_display::Error::NO_MEMORY), "no keymap");
				return;
			}
			is_written = protocol::wl_keyboard::events::keymap(client_.output(), id, protocol::wl_keyboard::KeymapFormat::XKB_V1,
				*handle, static_cast<std::uint32_t>(keymap.size()));
		}
		constexpr std::uint32_t REPEAT_INFO_SINCE = 4;
		if (version >= REPEAT_INFO_SINCE) {
			is_written = is_written && protocol::wl_keyboard::events::repeat_info(client_.output(), id, REPEAT_RATE, REPEAT_DELAY);
		}
		if (!is_written) {
			client_.lost_event();
			return;
		}
		server.add_keyboard(client_, id);
	}

	void get_touch(const wire::ObjectId self, const wire::ObjectId id) override
	{
		static_cast<void>(client_.add(id, protocol::wl_touch::interface, client_.version_of(self), std::make_unique<Touch>()));
	}

	void release(wire::ObjectId) override {}

private:
	Client &client_;
};

} // namespace wayland::server::detail

namespace wayland::server {

void bind_output(Client &client, const wire::ObjectId id, const std::uint32_t version)
{
	if (!client.add(id, protocol::wl_output::interface, version, std::make_unique<detail::Output>())) {
		return;
	}
	const auto &screen = client.server().screen();
	const auto size = screen.size();
	auto &out = client.output();
	// no physical size: the monitor isn't asked (no EDID)
	bool is_written = protocol::wl_output::events::geometry(out, id, 0, 0, 0, 0, protocol::wl_output::Subpixel::UNKNOWN, "QOS",
		"screen", protocol::wl_output::Transform::NORMAL);
	const auto mode = static_cast<std::uint32_t>(protocol::wl_output::Mode::CURRENT) | static_cast<std::uint32_t>(protocol::wl_output::Mode::PREFERRED);
	is_written = is_written && protocol::wl_output::events::mode(out, id, mode, static_cast<std::int32_t>(size.width),
		static_cast<std::int32_t>(size.height), static_cast<std::int32_t>(screen.refresh_millihertz()));
	constexpr std::uint32_t SCALE_SINCE = 2;
	constexpr std::uint32_t NAME_SINCE = 4;
	if (version >= SCALE_SINCE) {
		is_written = is_written && protocol::wl_output::events::scale(out, id, 1);
	}
	if (version >= NAME_SINCE) {
		is_written = is_written && protocol::wl_output::events::name(out, id, "QOS-1")
			&& protocol::wl_output::events::description(out, id, "QOS's screen");
	}
	if (version >= SCALE_SINCE) {
		is_written = is_written && protocol::wl_output::events::done(out, id);
	}
	if (!is_written) {
		client.lost_event();
	}
}

void bind_seat(Client &client, const wire::ObjectId id, const std::uint32_t version)
{
	if (!client.add(id, protocol::wl_seat::interface, version, std::make_unique<detail::Seat>(client))) {
		return;
	}
	bool is_written = protocol::wl_seat::events::capabilities(client.output(), id, static_cast<std::uint32_t>(protocol::wl_seat::Capability::KEYBOARD));
	constexpr std::uint32_t NAME_SINCE = 2;
	if (version >= NAME_SINCE) {
		is_written = is_written && protocol::wl_seat::events::name(client.output(), id, "seat0");
	}
	if (!is_written) {
		client.lost_event();
	}
}

} // namespace wayland::server
