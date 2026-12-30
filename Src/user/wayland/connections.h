#pragma once

// The daemon's clients on QOS: a listener on the module fs's local sockets
// (Docs/FsLayers.md, "Local sockets"), a server::Client per stream that
// comes, their bytes in and out, and what rides on them (fs::Passed, where
// Linux has file descriptors): a client's pool comes as a memory token, the
// keymap goes out as one. Every program may connect.

#include "client.h"
#include "seams.h"
#include "server.h"
#include "shared_memory.h"

#include "qos/modules/fs.h"
#include "qos/modules/sockets.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace wayland::daemon {

// The name in fs, which a Linux client's libwayland makes of
// $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY with /run and wayland-0 (libposix takes
// an AF_UNIX path as the name; no file is made)
constexpr std::string_view SOCKET_NAME = "/run/wayland-0";

// What one client's handles stand for: the things that came with its
// bytes and aren't used yet, and those for it that aren't sent yet. One
// not used (a stream or listener the protocol has no place for, what is
// left when the client goes) is closed.
class PassedHandles final : public server::Handles {
public:
	PassedHandles(Places &places, SharedCopies &copies) : places_{places}, copies_{copies} {}
	~PassedHandles() override;
	PassedHandles(const PassedHandles &) = delete;
	PassedHandles &operator=(const PassedHandles &) = delete;

	// A thing that came
	wire::Handle take(const fs::Passed &passed);
	// A thing going out (a handle from share): it is no longer held here
	std::optional<fs::Passed> give(wire::Handle handle);

	std::unique_ptr<server::PoolMemory> open_pool(wire::Handle handle, std::uint32_t size) override;
	std::optional<wire::Handle> share(std::span<const std::byte> bytes) override;
	void drop(wire::Handle handle) override;

private:
	struct Held {
		wire::Handle handle;
		fs::Passed passed;
	};

	std::optional<fs::Passed> remove(wire::Handle handle);
	wire::Handle hold(const fs::Passed &passed);

	Places &places_;
	SharedCopies &copies_;
	std::vector<Held> held_;
	std::uint32_t next_ = 0;
};

class Connections {
public:
	// Listening on SOCKET_NAME; nullptr if the name is taken (another
	// server) or there are no local sockets
	static std::unique_ptr<Connections> listen(server::Server &server);
	~Connections();
	Connections(const Connections &) = delete;
	Connections &operator=(const Connections &) = delete;

	// Waits up to timeout_ms (sockets::NO_TIME_LIMIT: no limit) for a client, for bytes or
	// for an event in the program's mailbox (left there); takes in what clients sent
	void take_in(std::uint32_t timeout_ms);
	// What the server has for each client, out (as much as fits now: the
	// rest at the next call); clients that broke the protocol or went are
	// closed
	void send_out();

	std::size_t count() const { return connections_.size(); }

private:
	// A thing to send with the byte at in unsent
	struct UnsentThing {
		std::size_t at;
		fs::Passed passed;
	};

	struct Connection {
		Connection(server::Server &server, const fs::Accepted &accepted, Places &places, SharedCopies &copies);

		sockets::Stream stream;
		std::uint32_t program;
		PassedHandles handles;	// before client: the client gives its handles back to it when it goes
		std::unique_ptr<server::Client> client;
		std::vector<std::byte> unsent;
		std::vector<UnsentThing> unsent_things;	// in the order of at
		bool is_ending = false;	// closed once what is unsent is out
	};

	Connections(server::Server &server, sockets::Listener listener) : server_{server}, listener_{listener}, copies_{places_} {}
	void accept_all();
	void receive(Connection &connection);
	void take_output(Connection &connection);
	void send(Connection &connection);
	void close_ended();

	server::Server &server_;
	sockets::Listener listener_;
	Places places_;
	SharedCopies copies_;
	std::vector<std::unique_ptr<Connection>> connections_;
};

} // namespace wayland::daemon
