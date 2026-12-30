#pragma once
// Local sockets (local_sockets.cpp, interface in qos/modules/fs.h): two-way
// byte streams between programs on this machine, listened for by name.
//
// - Tables without a fixed size: streams and listeners (each kept once
//   made, reused, a generation in every handle), the holds (which program
//   holds which handle, how often: a copy of a program shares its
//   original's) and the waiting flows. One lock, held to look up and change
//   them and to copy bytes; nothing is allocated or freed while it is held
//   (a table grows beforehand, outside it), since the boot processor takes
//   it too.
// - Waiting: a flow records itself on what it waits for and is woken
//   (threads::wake) by whoever changes that: sending, receiving, closing,
//   connecting, a program's end.
// - Passed things (fs::send_passing): a queue beside each ring, each entry
//   at the count of bytes received before the byte it rides on; a stream or
//   listener on its way counts as one of its holders.
// - Ended programs: their holds go back in the boot processor's background
//   work (forget, from ended_programs.cpp), so the other side sees the end
//   within a tick, also while it waits.

#include "qos/modules/fs.h"
#include "qos/modules/sockets.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace fs::local_sockets {

// Everything program held given back (it ended): the boot processor's
// background work, as it takes the lock
void forget(std::uint32_t program);

// As the exports (fs.h), for program
std::uint32_t listen(std::uint32_t program, std::string_view name, ::sockets::Listener &listener);
std::uint32_t open(std::uint32_t program, std::string_view name, ::sockets::Stream &stream);
std::uint32_t accept(std::uint32_t program, ::sockets::Listener listener, Accepted &accepted);
std::uint32_t send(std::uint32_t program, ::sockets::Stream stream, std::span<const std::byte> data, std::span<const Passed> passed);
// count: how many things rode on the first byte given (those beyond passed
// are dropped)
std::uint32_t receive(std::uint32_t program, ::sockets::Stream stream, std::span<std::byte> buffer, std::span<Passed> passed,
	std::uint32_t &count);
bool close(std::uint32_t program, ::sockets::Stream stream);
bool close(std::uint32_t program, ::sockets::Listener listener);
std::uint32_t wait(std::uint32_t program, std::span<::sockets::WaitFor> things, std::uint32_t timeout_ms);

// The two halves of a wait, for the calling flow (fs::watch_sockets): it is
// recorded on things, whose ready is set; how many are ready, or NOT_WATCHED
std::uint32_t watch(std::uint32_t program, std::span<::sockets::WaitFor> things);
void unwatch(std::uint32_t program);

// A copy of a program holds what its original holds (fs::inherit); false
// if there is no memory for it
bool inherit(std::uint32_t program, std::uint32_t from);

} // namespace fs::local_sockets
