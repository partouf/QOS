// What sbin/update's client sends its daemon over the local socket
// "update", and the answer (protocol.cpp):
//
//   request: "install TARGET SIZE\n", then SIZE bytes: the file
//   answer:  one line, "installed ..." or "refused: ..."; then the daemon
//            closes the stream
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace update::protocol {

constexpr std::string_view SOCKET = "update";
// The largest file: a QOS volume's largest (65535 sectors of 512 bytes)
constexpr std::uint32_t MAX_FILE = 65535u * 512u;

std::string request_header(std::string_view target, std::uint32_t size);

struct Header {
	std::string target;
	std::uint32_t size;
	std::size_t length;	// of the header line, with its newline
};
// The request's header at the start of received: nullopt while its line
// isn't complete; is_bad when it is, but not a request (or too big)
std::optional<Header> header_of(std::string_view received, bool &is_bad);

constexpr std::string_view INSTALLED = "installed";

} // namespace update::protocol
