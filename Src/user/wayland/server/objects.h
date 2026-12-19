#pragma once

// The objects of each interface the server implements, made by binding a
// global (server.cpp's list) or by a request of an object made before.

#include "wire.h"

#include <cstdint>

namespace wayland::server {

class Client;

// wl_display, object 1, there from the start (core.cpp)
void add_display(Client &client);

void bind_compositor(Client &client, wire::ObjectId id, std::uint32_t version);	// compositor.cpp
void bind_shm(Client &client, wire::ObjectId id, std::uint32_t version);		// shm.cpp
void bind_wm_base(Client &client, wire::ObjectId id, std::uint32_t version);	// xdg_shell.cpp
void bind_output(Client &client, wire::ObjectId id, std::uint32_t version);	// output_seat.cpp
void bind_seat(Client &client, wire::ObjectId id, std::uint32_t version);	// output_seat.cpp

// A wl_callback for a request that makes one (wl_display.sync, wl_surface.frame)
bool add_callback(Client &client, wire::ObjectId id, std::uint32_t version);

} // namespace wayland::server
