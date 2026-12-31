// What sbin/update's client (and sbin/pkg) send its daemon over the local
// socket "update", and the answer (protocol.cpp):
//
//   request: "install TARGET SIZE\n", then SIZE bytes: the file (a module,
//            QKernel)
//            "package-file TARGET SIZE MANIFEST SIGNATURE\n", then the
//            package's manifest.json (MANIFEST bytes), its manifest.sig
//            (SIGNATURE bytes) and the file (SIZE bytes): a package's
//            system file on the QOS volume (Docs/Packages.md)
//            "package-remove TARGET MANIFEST SIGNATURE\n", then the
//            manifest.json and manifest.sig of the package whose file
//            TARGET is
//            "remove TARGET\n": a network driver taken out of mods/, whose
//            file stays in lib/ (sbin/netmod)
//   answer:  one line, "installed ...", "removed ..." or "refused: ...";
//            then the daemon closes the stream
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace update::protocol {

constexpr std::string_view SOCKET = "update";
// The largest file: a QOS volume's largest (65535 sectors of 512 bytes)
constexpr std::uint32_t MAX_FILE = 65535u * 512u;
constexpr std::uint32_t MAX_MANIFEST = 4u * 1024u * 1024u;
constexpr std::uint32_t MAX_SIGNATURE = 64u * 1024u;

enum class Kind : std::uint8_t {
	INSTALL,
	PACKAGE_FILE,
	PACKAGE_REMOVE,
	REMOVE,
};

std::string request_header(std::string_view target, std::uint32_t size);
std::string remove_header(std::string_view target);
std::string package_file_header(std::string_view target, std::uint32_t size, std::uint32_t manifest_size,
	std::uint32_t signature_size);
std::string package_remove_header(std::string_view target, std::uint32_t manifest_size, std::uint32_t signature_size);

struct Header {
	Kind kind;
	std::string target;
	std::uint32_t size = 0;	// the file's (INSTALL, PACKAGE_FILE)
	std::uint32_t manifest_size = 0;
	std::uint32_t signature_size = 0;
	std::size_t length = 0;	// of the header line, with its newline

	// What follows the header line
	std::uint64_t body_size() const;
};
// The request's header at the start of received: nullopt while its line
// isn't complete; is_bad when it is, but not a request (or too big)
std::optional<Header> header_of(std::string_view received, bool &is_bad);

constexpr std::string_view INSTALLED = "installed";
constexpr std::string_view REMOVED = "removed";

} // namespace update::protocol
