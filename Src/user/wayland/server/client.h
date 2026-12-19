#pragma once

// One connected client: its objects (by the ids it chose), the bytes and
// handles that came and aren't taken apart yet, and what goes back. The
// generated handlers (protocol.h) are the objects; Client checks each
// message before it reaches one: the object exists, the opcode is known and
// within the version bound, the arguments decode, new ids are free, objects
// named exist and are of the interface the protocol says.

#include "protocol.h"
#include "seams.h"
#include "wire.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace wayland::server {

class Server;

class Client {
public:
	Client(Server &server, Handles &handles);
	~Client();
	Client(const Client &) = delete;
	Client &operator=(const Client &) = delete;

	// What came on the connection, in order. false once the client broke
	// the protocol: send what output() holds (the error), then close.
	bool receive(std::span<const std::byte> bytes, std::span<const wire::Handle> handles);

	wire::Output &output() { return output_; }
	bool is_broken() const { return is_broken_; }

	// For the objects:
	Server &server() { return server_; }
	Handles &handles() { return handles_; }

	// handler as the object id of interface, at version; false if the id is
	// taken (the client is then broken)
	bool add(wire::ObjectId id, const wire::Interface &interface, std::uint32_t version,
		std::unique_ptr<wire::RequestReceiver> handler);
	// The object goes (after the message being handled); delete_id for the
	// client's own ids
	void remove(wire::ObjectId id);

	// The object id as an Implementation of interface; nullptr if there is
	// none of that interface
	template <typename Implementation>
	Implementation *find(const wire::ObjectId id, const wire::Interface &interface)
	{
		auto *const object = find_object(id);
		return object != nullptr && object->interface == &interface && !object->is_removed
			? static_cast<Implementation *>(object->handler.get())
			: nullptr;
	}
	std::uint32_t version_of(wire::ObjectId id);

	// wl_display.error; the client is broken from then on
	void post_error(wire::ObjectId object, std::uint32_t code, std::string_view message);
	// For when an event can't be written (too large): the client can't go on
	void lost_event();

private:
	struct Object {
		std::uint32_t id;
		const wire::Interface *interface;
		std::uint32_t version;
		std::unique_ptr<wire::RequestReceiver> handler;
		bool is_removed;
	};

	Object *find_object(wire::ObjectId id);
	// false: wait for more (a handle not there yet) or broken
	bool handle_one(const wire::Message &message);
	bool check_objects(const wire::MessageSpec &spec, std::span<const wire::Argument> arguments);
	void take_removed();

	Server &server_;
	Handles &handles_;
	std::vector<Object> objects_;	// by id (programs have no std::map)
	std::vector<std::byte> bytes_;
	std::vector<wire::Handle> waiting_handles_;
	wire::Output output_;
	bool is_broken_ = false;
	bool is_dispatching_ = false;	// a handler runs: removed objects stay until it returns
};

} // namespace wayland::server
