// What goes over a local socket besides bytes: descriptors passed
// (SCM_RIGHTS) and SOCK_SEQPACKET's whole messages (local_transfer.cpp)
#pragma once

#include "sockets/detail/local_record.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace qos::posix::local_sockets::detail {

namespace descriptors = qos::posix::descriptors;

std::expected<fs::Passed, int> passed_of(const int fd);
int descriptor_of(const fs::Passed &thing);
ssize_t send_packet(LocalSocket &socket, const bool is_nonblocking, const std::span<const std::byte> data,
	const std::span<const fs::Passed> passed);
bool receive_exactly(const ::sockets::Stream stream, std::span<std::byte> into);
ssize_t receive_packet(LocalSocket &socket, const bool is_nonblocking, const std::span<std::byte> into,
	const std::span<fs::Passed> passed, std::uint32_t &count, bool &is_cut);
ssize_t send_passing(const descriptors::OpenFile file, const std::span<const std::byte> data, const int flags,
	const std::span<const fs::Passed> passed);
ssize_t receive_passing(const descriptors::OpenFile file, const std::span<std::byte> into, const int flags,
	const std::span<fs::Passed> passed, std::uint32_t &count, bool &is_cut);

} // namespace qos::posix::local_sockets::detail
