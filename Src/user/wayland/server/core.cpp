// wl_display, wl_registry and wl_callback (objects.h)

#include "client.h"
#include "objects.h"
#include "server.h"

#include <memory>
#include <string>

namespace wayland::server::detail {

namespace protocol = wayland::protocol;

class Callback final : public protocol::wl_callback::RequestHandler {};

class Registry final : public protocol::wl_registry::RequestHandler {
public:
	explicit Registry(Client &client) : client_{client} {}

protected:
	void bind(const wire::ObjectId self, const std::uint32_t name, const wire::NewObject id) override
	{
		for (const auto &global : client_.server().globals()) {
			if (global.name != name) {
				continue;
			}
			if (id.interface != global.interface->name || id.version == 0 || id.version > global.version) {
				client_.post_error(self, static_cast<std::uint32_t>(protocol::wl_display::Error::INVALID_OBJECT),
					"bind: " + std::string{id.interface} + " version " + std::to_string(id.version) + " isn't offered as "
						+ std::to_string(name));
				return;
			}
			global.bind(client_, id.id, id.version);
			return;
		}
		client_.post_error(self, static_cast<std::uint32_t>(protocol::wl_display::Error::INVALID_OBJECT),
			"bind: no global " + std::to_string(name));
	}

private:
	Client &client_;
};

class Display final : public protocol::wl_display::RequestHandler {
public:
	explicit Display(Client &client) : client_{client} {}

protected:
	void sync(wire::ObjectId, const wire::ObjectId callback) override
	{
		if (!add_callback(client_, callback, 1)) {
			return;
		}
		if (!protocol::wl_callback::events::done(client_.output(), callback, client_.server().next_serial())) {
			client_.lost_event();
		}
		client_.remove(callback);
	}

	void get_registry(wire::ObjectId, const wire::ObjectId registry) override
	{
		if (!client_.add(registry, protocol::wl_registry::interface, 1, std::make_unique<Registry>(client_))) {
			return;
		}
		for (const auto &global : client_.server().globals()) {
			if (!protocol::wl_registry::events::global(client_.output(), registry, global.name, global.interface->name, global.version)) {
				client_.lost_event();
			}
		}
	}

private:
	Client &client_;
};

} // namespace wayland::server::detail

namespace wayland::server {

void add_display(Client &client)
{
	static_cast<void>(client.add(wire::ObjectId{1}, protocol::wl_display::interface, 1, std::make_unique<detail::Display>(client)));
}

bool add_callback(Client &client, const wire::ObjectId id, const std::uint32_t version)
{
	return client.add(id, protocol::wl_callback::interface, version, std::make_unique<detail::Callback>());
}

} // namespace wayland::server
