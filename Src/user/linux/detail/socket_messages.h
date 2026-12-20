// Linux's message structures (msghdr, mmsghdr, cmsghdr) and their
// control data to and from libposix's (socket_messages.cpp)
#pragma once

#include <sys/socket.h>
#include <sys/uio.h>

#include <cstdint>
#include <vector>

namespace linux_layer::sockets::detail {

constexpr std::uint32_t CLOSE_ON_EXEC_FLAG = 1;		// FD_CLOEXEC for fcntl's F_SETFD (Linux's command 2)

// Linux's struct msghdr, with its size_t lengths
struct Message {
	void *name;
	std::uint32_t name_length;
	iovec *parts;
	std::uintptr_t part_count;
	void *control;
	std::uintptr_t control_length;
	std::int32_t flags;
};
static_assert(sizeof(Message) == (sizeof(void *) == 8 ? 56 : 28));

// Linux's struct mmsghdr
struct Messages {
	Message message;
	std::uint32_t length;
};
static_assert(sizeof(Messages) == (sizeof(void *) == 8 ? 64 : 32));

// Linux's timevals for SO_RCVTIMEO and SO_SNDTIMEO: a long each, i386's

// Linux's struct cmsghdr: its length a size_t, so in 64-bit its data starts
// 16 bytes in, where libposix's (a socklen_t) has 12 and aligns it to 16;
// SOL_SOCKET, SCM_RIGHTS and MSG_CTRUNC have Linux's values in both
struct ControlHeader {
	std::uintptr_t length;
	std::int32_t level;
	std::int32_t type;
};
constexpr std::uintptr_t control_align(const std::uintptr_t length)
{
	return (length + sizeof(std::uintptr_t) - 1) & ~(sizeof(std::uintptr_t) - 1);
}
constexpr std::uintptr_t CONTROL_HEADER = control_align(sizeof(ControlHeader));
constexpr std::uint32_t CLOSE_RECEIVED_ON_EXEC = 0x40000000;	// MSG_CMSG_CLOEXEC

msghdr own_message(const Message &message);
bool control_data(const Message &message, std::vector<char> &own);
void give_control_data(msghdr &own, Message &message, const bool closes_on_exec);

} // namespace linux_layer::sockets::detail
