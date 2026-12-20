// Linux's message structures (see socket_messages.h)
#include "detail/socket_messages.h"

#include "sockets.h"
#include "files.h"
#include "threads.h"
#include "translation.h"

#include "../compat/posix/readiness.h"
#include "../compat/posix/sockets/sockets.h"

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

namespace linux_layer::sockets::detail {

// QOS's msghdr for Linux's, without control data (control_data does that)
msghdr own_message(const Message &message)
{
	msghdr own{};
	own.msg_name = message.name;
	own.msg_namelen = message.name_length;
	own.msg_iov = message.parts;
	own.msg_iovlen = static_cast<int>(message.part_count);
	return own;
}

// The descriptors a Linux message's control data passes (SCM_RIGHTS), in
// libposix's form into own (sized for them); false for anything else in it
bool control_data(const Message &message, std::vector<char> &own)
{
	std::vector<int> passed;
	const auto *const bytes = static_cast<const char *>(message.control);
	for (std::uintptr_t at = 0; message.control != nullptr && at + CONTROL_HEADER <= message.control_length;) {
		ControlHeader header;
		std::memcpy(&header, bytes + at, sizeof(header));
		if (header.length < CONTROL_HEADER || at + header.length > message.control_length
			|| header.level != SOL_SOCKET || header.type != SCM_RIGHTS) {
			return false;
		}
		const auto count = (header.length - CONTROL_HEADER) / sizeof(int);
		for (std::uintptr_t i = 0; i < count; ++i) {
			int descriptor;
			std::memcpy(&descriptor, bytes + at + CONTROL_HEADER + i * sizeof(int), sizeof(int));
			passed.push_back(descriptor);
		}
		at += control_align(header.length);
	}
	own.clear();
	if (!passed.empty()) {
		own.resize(CMSG_SPACE(passed.size() * sizeof(int)));
		auto *const header = reinterpret_cast<cmsghdr *>(own.data());
		header->cmsg_len = static_cast<socklen_t>(CMSG_LEN(passed.size() * sizeof(int)));
		header->cmsg_level = SOL_SOCKET;
		header->cmsg_type = SCM_RIGHTS;
		std::memcpy(CMSG_DATA(header), passed.data(), passed.size() * sizeof(int));
	}
	return true;
}

// The descriptors received (libposix's control data in own) into the Linux
// message's, as far as it has room (else MSG_CTRUNC, the rest closed);
// closed on exec if asked
void give_control_data(msghdr &own, Message &message, const bool closes_on_exec)
{
	std::uintptr_t used = 0;
	auto *const bytes = static_cast<char *>(message.control);
	for (auto *header = CMSG_FIRSTHDR(&own); header != nullptr; header = CMSG_NXTHDR(&own, header)) {
		if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS) {
			continue;
		}
		const auto count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
		const auto fits = message.control_length > used + CONTROL_HEADER
			? std::min<std::uintptr_t>(count, (message.control_length - used - CONTROL_HEADER) / sizeof(int)) : 0;
		for (std::uintptr_t i = 0; i < count; ++i) {
			int descriptor;
			std::memcpy(&descriptor, CMSG_DATA(header) + i * sizeof(int), sizeof(int));
			if (i >= fits) {
				::close(descriptor);
				continue;
			}
			if (closes_on_exec) {
				static_cast<void>(files::control(static_cast<std::uint32_t>(descriptor), 2, CLOSE_ON_EXEC_FLAG));
			}
			std::memcpy(bytes + used + CONTROL_HEADER + i * sizeof(int), &descriptor, sizeof(int));
		}
		if (fits < count) {
			own.msg_flags |= MSG_CTRUNC;
		}
		if (fits != 0) {
			const ControlHeader linux_header{CONTROL_HEADER + fits * sizeof(int), SOL_SOCKET, SCM_RIGHTS};
			std::memcpy(bytes + used, &linux_header, sizeof(linux_header));
			used += control_align(linux_header.length);
		}
	}
	message.control_length = used;
}

} // namespace linux_layer::sockets::detail
