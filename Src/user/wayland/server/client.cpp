// One connected client (client.h)

#include "client.h"

#include "objects.h"
#include "server.h"

#include <algorithm>
#include <array>
#include <string>

namespace wayland::server::detail {

namespace protocol = wayland::protocol;

constexpr wire::ObjectId DISPLAY{1};

std::uint32_t error_code(const protocol::wl_display::Error error)
{
	return static_cast<std::uint32_t>(error);
}

} // namespace wayland::server::detail

namespace wayland::server {

Client::Client(Server &server, Handles &handles) : server_{server}, handles_{handles}
{
	add_display(*this);
}

Client::~Client()
{
	// The objects' destructors tell the server (windows, keyboards), and find none of the others
	auto objects = std::move(objects_);
	objects_.clear();
	objects.clear();
	server_.forget(*this);
	for (const auto handle : waiting_handles_) {
		handles_.drop(handle);
	}
}

bool Client::receive(const std::span<const std::byte> bytes, const std::span<const wire::Handle> handles)
{
	if (is_broken_) {
		for (const auto handle : handles) {
			handles_.drop(handle);
		}
		return false;
	}
	bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
	waiting_handles_.insert(waiting_handles_.end(), handles.begin(), handles.end());
	std::size_t used = 0;
	while (!is_broken_) {
		const auto message = wire::first_message(std::span{bytes_}.subspan(used));
		if (!message) {
			post_error(detail::DISPLAY, detail::error_code(protocol::wl_display::Error::INVALID_METHOD), "a message of a wrong size");
			break;
		}
		if (!*message || !handle_one(**message)) {
			break;
		}
		used += (*message)->header.size;
		take_removed();
	}
	bytes_.erase(bytes_.begin(), bytes_.begin() + static_cast<std::ptrdiff_t>(used));
	return !is_broken_;
}

bool Client::handle_one(const wire::Message &message)
{
	const auto &[header, body] = message;
	auto *const object = find_object(header.object);
	if (object == nullptr || object->is_removed) {
		post_error(detail::DISPLAY, detail::error_code(protocol::wl_display::Error::INVALID_OBJECT),
			"no object " + std::to_string(static_cast<std::uint32_t>(header.object)));
		return false;
	}
	const auto &interface = *object->interface;
	if (header.opcode >= interface.requests.size() || interface.requests[header.opcode].since > object->version) {
		post_error(header.object, detail::error_code(protocol::wl_display::Error::INVALID_METHOD),
			std::string{interface.name} + ": no request " + std::to_string(header.opcode));
		return false;
	}
	const auto &spec = interface.requests[header.opcode];
	std::array<wire::Argument, protocol::MOST_ARGUMENTS> arguments{};
	const auto used = wire::decode(spec, body, waiting_handles_, arguments);
	if (!used && used.error() == wire::WireError::MISSING_HANDLE) {
		return false;	// its handle comes later
	}
	if (!used) {
		post_error(header.object, detail::error_code(protocol::wl_display::Error::INVALID_METHOD),
			std::string{interface.name} + "." + std::string{spec.name} + ": arguments that don't fit");
		return false;
	}
	waiting_handles_.erase(waiting_handles_.begin(), waiting_handles_.begin() + *used);
	if (!check_objects(spec, std::span{arguments}.first(spec.arguments.size()))) {
		return false;
	}
	is_dispatching_ = true;
	object->handler->receive_request(header.object, header.opcode, std::span{arguments}.first(spec.arguments.size()));
	if (spec.is_destructor) {
		remove(header.object);
	}
	is_dispatching_ = false;
	return !is_broken_;
}

bool Client::check_objects(const wire::MessageSpec &spec, const std::span<const wire::Argument> arguments)
{
	for (std::size_t i = 0; i < arguments.size(); ++i) {
		const auto &argument = spec.arguments[i];
		const auto id = wire::ObjectId{arguments[i].value};
		if (argument.type == wire::ArgumentType::NEW_ID) {
			if (arguments[i].value >= wire::FIRST_SERVER_ID || find_object(id) != nullptr) {
				post_error(detail::DISPLAY, detail::error_code(protocol::wl_display::Error::INVALID_OBJECT),
					"new id " + std::to_string(arguments[i].value) + " not free");
				return false;
			}
		} else if (argument.type == wire::ArgumentType::OBJECT && id != wire::ObjectId::NONE) {
			const auto *const object = find_object(id);
			if (object == nullptr || object->is_removed || (argument.interface != nullptr && object->interface != argument.interface)) {
				post_error(detail::DISPLAY, detail::error_code(protocol::wl_display::Error::INVALID_OBJECT),
					"object " + std::to_string(arguments[i].value) + " isn't there or of another kind");
				return false;
			}
		}
	}
	return true;
}

bool Client::add(const wire::ObjectId id, const wire::Interface &interface, const std::uint32_t version,
	std::unique_ptr<wire::RequestReceiver> handler)
{
	const auto number = static_cast<std::uint32_t>(id);
	const auto where = std::ranges::lower_bound(objects_, number, {}, &Object::id);
	if (where != objects_.end() && where->id == number) {
		post_error(detail::DISPLAY, detail::error_code(protocol::wl_display::Error::INVALID_OBJECT), "id taken");
		return false;
	}
	objects_.insert(where, Object{.id = number, .interface = &interface, .version = version, .handler = std::move(handler), .is_removed = false});
	return true;
}

void Client::remove(const wire::ObjectId id)
{
	auto *const object = find_object(id);
	if (object == nullptr || object->is_removed) {
		return;
	}
	object->is_removed = true;
	if (static_cast<std::uint32_t>(id) < wire::FIRST_SERVER_ID
		&& !protocol::wl_display::events::delete_id(output_, detail::DISPLAY, static_cast<std::uint32_t>(id))) {
		lost_event();
	}
	if (!is_dispatching_) {
		take_removed();
	}
}

std::uint32_t Client::version_of(const wire::ObjectId id)
{
	const auto *const object = find_object(id);
	return object != nullptr ? object->version : 0;
}

void Client::post_error(const wire::ObjectId object, const std::uint32_t code, const std::string_view message)
{
	if (is_broken_) {
		return;
	}
	static_cast<void>(protocol::wl_display::events::error(output_, detail::DISPLAY, object, code, message));
	is_broken_ = true;
}

void Client::lost_event()
{
	post_error(detail::DISPLAY, detail::error_code(protocol::wl_display::Error::IMPLEMENTATION), "an event too large");
}

Client::Object *Client::find_object(const wire::ObjectId id)
{
	const auto number = static_cast<std::uint32_t>(id);
	const auto found = std::ranges::lower_bound(objects_, number, {}, &Object::id);
	return found != objects_.end() && found->id == number ? &*found : nullptr;
}

// The objects removed while a message was handled go only after it, as one
// may have removed itself
void Client::take_removed()
{
	// moved out first: a handler's destructor may look at the others
	std::vector<Object> removed;
	for (auto &object : objects_) {
		if (object.is_removed) {
			removed.push_back(std::move(object));
		}
	}
	std::erase_if(objects_, [](const Object &object) { return object.is_removed; });
	removed.clear();
}

} // namespace wayland::server
