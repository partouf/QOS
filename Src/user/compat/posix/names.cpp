// Names to addresses and back (<netdb.h>, gethostname in <unistd.h>). No
// DNS yet: a name is looked up in a list of sources, in order (SOURCES:
// a numeric address, then etc/hosts); DNS will be one more entry. IPv4
// only: AF_INET6 is declared in the headers, not supported
// (Docs/PosixSockets.md, "Names").
#include <errno.h>
#include <net/if.h>
#include <sys/utsname.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#include "address_text.h"
#include "hosts_file.h"
#include "services.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>

extern "C" {
int h_errno;
}

namespace qos::posix::names::detail {

constexpr const char *HOSTS_PATH = "etc/hosts";
constexpr const char *HOSTNAME_PATH = "etc/hostname";
constexpr std::string_view DEFAULT_HOSTNAME = "qos";
constexpr std::size_t MAX_ADDRESSES = 16;	// per name
constexpr std::size_t MAX_NAME = 255;
constexpr address_text::Ipv4 LOOPBACK{127, 0, 0, 1};

// What a name was found as
struct Found {
	std::array<address_text::Ipv4, MAX_ADDRESSES> addresses;
	std::size_t count = 0;
	std::string canonical;	// the name's canonical form (the name itself if it has none)

	void add(const address_text::Ipv4 &address)
	{
		for (std::size_t i = 0; i < count; ++i) {
			if (addresses[i] == address) {
				return;
			}
		}
		if (count < addresses.size()) {
			addresses[count++] = address;
		}
	}
};

// A whole (small) file, empty if it can't be read
std::string text_of_file(const char *path)
{
	std::string text;
	const int fd = open(path, O_RDONLY);
	if (fd < 0) {
		return text;
	}
	char block[512];
	for (;;) {
		const auto count = read(fd, block, sizeof(block));
		if (count <= 0) {
			break;
		}
		text.append(block, static_cast<std::size_t>(count));
	}
	close(fd);
	return text;
}

// The sources a name is looked up in, in order: each true if it found the name
bool find_numeric(const std::string_view name, Found &found)
{
	const auto address = address_text::parse_ipv4_classic(name);
	if (!address) {
		return false;
	}
	found.add(*address);
	found.canonical = name;
	return true;
}

bool find_in_hosts_file(const std::string_view name, Found &found)
{
	const auto text = text_of_file(HOSTS_PATH);
	for (std::string_view rest = text; !rest.empty();) {
		const auto line = hosts_file::read_line(hosts_file::next_line(rest));
		if (line && hosts_file::has_name(*line, name)) {
			if (found.count == 0) {
				found.canonical = line->name;
			}
			found.add(line->address);
		}
	}
	return found.count != 0;
}

using Source = bool (*)(std::string_view name, Found &found);
constexpr Source SOURCES[] = {find_numeric, find_in_hosts_file};

std::optional<Found> find(const std::string_view name)
{
	if (name.empty() || name.size() > MAX_NAME) {
		return std::nullopt;
	}
	for (const auto source : SOURCES) {
		Found found;
		if (source(name, found)) {
			return found;
		}
	}
	return std::nullopt;
}

// The first name etc/hosts has for address, empty if none
std::string name_of(const address_text::Ipv4 &address)
{
	const auto text = text_of_file(HOSTS_PATH);
	for (std::string_view rest = text; !rest.empty();) {
		const auto line = hosts_file::read_line(hosts_file::next_line(rest));
		if (line && line->address == address) {
			return std::string{line->name};
		}
	}
	return {};
}

std::string hostname()
{
	const auto text = text_of_file(HOSTNAME_PATH);
	std::string_view rest = text;
	auto name = hosts_file::next_line(rest);
	while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) {
		name.remove_prefix(1);
	}
	while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) {
		name.remove_suffix(1);
	}
	return std::string{name.empty() || name.size() > MAX_NAME ? DEFAULT_HOSTNAME : name};
}

// Text into out ('\0'-terminated); false if it doesn't fit
bool copy_text(const std::string_view text, char *out, const std::size_t size)
{
	if (out == nullptr || text.size() + 1 > size) {
		return false;
	}
	std::memcpy(out, text.data(), text.size());
	out[text.size()] = '\0';
	return true;
}

// One result of getaddrinfo: the entry and its address in one block
struct Result {
	addrinfo info;
	sockaddr_in address;
};

int protocol_of(const int socket_type, const int asked)
{
	if (asked != 0) {
		return asked;
	}
	return socket_type == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP;
}

bool is_supported_flags(const int flags)
{
	constexpr int KNOWN = AI_PASSIVE | AI_CANONNAME | AI_NUMERICHOST | AI_V4MAPPED | AI_ALL | AI_ADDRCONFIG
		| AI_NUMERICSERV;
	return (flags & ~KNOWN) == 0;
}

// h_addr_list and its addresses for gethostbyname: one static result
struct HostResult {
	hostent entry;
	char name[MAX_NAME + 1];
	char *aliases[1];
	in_addr addresses[MAX_ADDRESSES];
	char *address_list[MAX_ADDRESSES + 1];
};
constinit HostResult host_result{};

} // namespace qos::posix::names::detail

int getaddrinfo(const char *__restrict node, const char *__restrict service, const struct addrinfo *__restrict hints,
	struct addrinfo **__restrict result)
{
	namespace detail = qos::posix::names::detail;
	const addrinfo none{};
	const addrinfo &asked = hints != nullptr ? *hints : none;
	if (result == nullptr) {
		return EAI_FAIL;
	}
	*result = nullptr;
	if (!detail::is_supported_flags(asked.ai_flags)) {
		return EAI_BADFLAGS;
	}
	if (asked.ai_family == AF_INET6) {
		return EAI_FAMILY;	// IPv6 is declared, not supported
	}
	if (asked.ai_family != AF_UNSPEC && asked.ai_family != AF_INET) {
		return EAI_FAMILY;
	}
	if (asked.ai_socktype != 0 && asked.ai_socktype != SOCK_STREAM && asked.ai_socktype != SOCK_DGRAM) {
		return EAI_SOCKTYPE;
	}
	if (node == nullptr && service == nullptr) {
		return EAI_NONAME;
	}

	std::uint16_t port = 0;
	if (service != nullptr) {
		const std::string_view text{service};
		const auto found_port = qos::posix::services::port_of(text);
		const bool is_number = !text.empty() && text.find_first_not_of("0123456789") == std::string_view::npos;
		if (!found_port) {
			return EAI_SERVICE;
		}
		if ((asked.ai_flags & AI_NUMERICSERV) != 0 && !is_number) {
			return EAI_NONAME;
		}
		port = *found_port;
	}

	detail::Found found;
	if (node == nullptr) {
		found.add((asked.ai_flags & AI_PASSIVE) != 0 ? qos::posix::address_text::Ipv4{} : detail::LOOPBACK);
	} else if ((asked.ai_flags & AI_NUMERICHOST) != 0) {
		if (!detail::find_numeric(node, found)) {
			return EAI_NONAME;
		}
	} else if (const auto named = detail::find(node)) {
		found = *named;
	} else {
		return EAI_NONAME;
	}

	const int both[] = {SOCK_STREAM, SOCK_DGRAM};
	const int one[] = {asked.ai_socktype};
	const std::span<const int> socket_types = asked.ai_socktype == 0 ? std::span<const int>{both} : std::span<const int>{one};
	addrinfo **next = result;
	for (std::size_t i = 0; i < found.count; ++i) {
		for (const int socket_type : socket_types) {
			auto *entry = static_cast<detail::Result *>(calloc(1, sizeof(detail::Result)));
			if (entry == nullptr) {
				freeaddrinfo(*result);
				*result = nullptr;
				return EAI_MEMORY;
			}
			entry->address.sin_family = AF_INET;
			entry->address.sin_port = htons(port);
			std::memcpy(&entry->address.sin_addr.s_addr, found.addresses[i].data(), 4);
			entry->info.ai_family = AF_INET;
			entry->info.ai_socktype = socket_type;
			entry->info.ai_protocol = detail::protocol_of(socket_type, asked.ai_protocol);
			entry->info.ai_addrlen = sizeof(sockaddr_in);
			entry->info.ai_addr = reinterpret_cast<sockaddr *>(&entry->address);
			*next = &entry->info;
			next = &entry->info.ai_next;
		}
	}
	if ((asked.ai_flags & AI_CANONNAME) != 0 && *result != nullptr && node != nullptr) {
		(*result)->ai_canonname = strdup(found.canonical.c_str());
		if ((*result)->ai_canonname == nullptr) {
			freeaddrinfo(*result);
			*result = nullptr;
			return EAI_MEMORY;
		}
	}
	return 0;
}

void freeaddrinfo(struct addrinfo *list)
{
	while (list != nullptr) {
		auto *const next = list->ai_next;
		free(list->ai_canonname);
		free(list);	// the entry is the first member of its block
		list = next;
	}
}

const char *gai_strerror(const int error)
{
	switch (error) {
	case 0:
		return "Success";
	case EAI_BADFLAGS:
		return "Bad value for ai_flags";
	case EAI_NONAME:
		return "Name or service not known";
	case EAI_AGAIN:
		return "Temporary failure in name resolution";
	case EAI_FAIL:
		return "Non-recoverable failure in name resolution";
	case EAI_FAMILY:
		return "ai_family not supported";
	case EAI_SOCKTYPE:
		return "ai_socktype not supported";
	case EAI_SERVICE:
		return "Servname not supported for ai_socktype";
	case EAI_MEMORY:
		return "Memory allocation failure";
	case EAI_SYSTEM:
		return "System error";
	case EAI_OVERFLOW:
		return "Result too large for supplied buffer";
	default:
		return "Unknown error";
	}
}

int getnameinfo(const struct sockaddr *__restrict address, const socklen_t address_length, char *__restrict host,
	const socklen_t host_length, char *__restrict service, const socklen_t service_length, const int flags)
{
	namespace detail = qos::posix::names::detail;
	namespace address_text = qos::posix::address_text;
	if (address == nullptr) {
		return EAI_FAIL;
	}
	std::uint16_t port = 0;
	if (address->sa_family == AF_INET && address_length >= sizeof(sockaddr_in)) {
		const auto *const ipv4 = reinterpret_cast<const sockaddr_in *>(address);
		port = ntohs(ipv4->sin_port);
		if (host != nullptr && host_length != 0) {
			address_text::Ipv4 octets;
			std::memcpy(octets.data(), &ipv4->sin_addr.s_addr, octets.size());
			std::string name = (flags & NI_NUMERICHOST) != 0 ? std::string{} : detail::name_of(octets);
			if (name.empty() && (flags & NI_NAMEREQD) != 0) {
				return EAI_NONAME;
			}
			if (!name.empty() && (flags & NI_NOFQDN) != 0) {
				name.resize(std::min(name.size(), name.find('.')));
			}
			if (name.empty()) {
				char text[INET_ADDRSTRLEN];
				(void)address_text::format_ipv4(octets, text);	// always fits
				name = text;
			}
			if (!detail::copy_text(name, host, host_length)) {
				return EAI_OVERFLOW;
			}
		}
	} else if (address->sa_family == AF_INET6 && address_length >= sizeof(sockaddr_in6)) {
		// formatting needs no IPv6 stack: numeric only
		const auto *const ipv6 = reinterpret_cast<const sockaddr_in6 *>(address);
		port = ntohs(ipv6->sin6_port);
		if (host != nullptr && host_length != 0) {
			if ((flags & NI_NAMEREQD) != 0) {
				return EAI_NONAME;
			}
			address_text::Ipv6 bytes;
			std::memcpy(bytes.data(), &ipv6->sin6_addr, bytes.size());
			if (!address_text::format_ipv6(bytes, std::span<char>{host, host_length})) {
				return EAI_OVERFLOW;
			}
		}
	} else {
		return EAI_FAMILY;
	}
	if (service != nullptr && service_length != 0) {
		std::string_view name = (flags & NI_NUMERICSERV) != 0 ? std::string_view{} : qos::posix::services::name_of(port);
		char number[6];
		if (name.empty()) {
			const auto [end, error] = std::to_chars(number, number + sizeof(number), port);
			name = std::string_view{number, static_cast<std::size_t>(end - number)};
		}
		if (!detail::copy_text(name, service, service_length)) {
			return EAI_OVERFLOW;
		}
	}
	return 0;
}

struct hostent *gethostbyname(const char *name)
{
	namespace detail = qos::posix::names::detail;
	if (name == nullptr) {
		h_errno = HOST_NOT_FOUND;
		return nullptr;
	}
	const auto found = detail::find(name);
	if (!found) {
		h_errno = HOST_NOT_FOUND;
		return nullptr;
	}
	auto &result = detail::host_result;
	result = {};
	(void)detail::copy_text(found->canonical, result.name, sizeof(result.name));	// find checked the length
	for (std::size_t i = 0; i < found->count; ++i) {
		std::memcpy(&result.addresses[i].s_addr, found->addresses[i].data(), 4);
		result.address_list[i] = reinterpret_cast<char *>(&result.addresses[i]);
	}
	result.entry = hostent{.h_name = result.name, .h_aliases = result.aliases, .h_addrtype = AF_INET,
		.h_length = sizeof(in_addr), .h_addr_list = result.address_list};
	return &result.entry;
}

int gethostname(char *name, const size_t length)
{
	namespace detail = qos::posix::names::detail;
	if (!detail::copy_text(detail::hostname(), name, length)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	return 0;
}

namespace qos::posix::names::detail {

struct Protocol {
	const char *name;
	int number;
};

constexpr Protocol PROTOCOLS[] = {
	{"ip", IPPROTO_IP}, {"icmp", IPPROTO_ICMP}, {"tcp", IPPROTO_TCP}, {"udp", IPPROTO_UDP}, {"ipv6", IPPROTO_IPV6},
	{"raw", IPPROTO_RAW},
};

struct protoent *protocol_entry(const Protocol &protocol)
{
	static char *no_aliases[] = {nullptr};
	static struct protoent entry;
	entry = {const_cast<char *>(protocol.name), no_aliases, protocol.number};
	return &entry;
}

// A service's entry for protocol (nullptr: "tcp"); nullptr if the
// protocol isn't tcp or udp
struct servent *service_entry(const std::string_view name, const std::uint16_t port, const char *protocol)
{
	static char *no_aliases[] = {nullptr};
	static char tcp[] = "tcp";
	static char udp[] = "udp";
	static struct servent entry;
	const std::string_view asked = protocol != nullptr ? protocol : "tcp";
	if (asked != "tcp" && asked != "udp") {
		return nullptr;
	}
	// name_of's names are string literals: '\0' after them
	entry = {const_cast<char *>(name.data()), no_aliases, htons(port), asked == "tcp" ? tcp : udp};
	return &entry;
}

} // namespace qos::posix::names::detail

struct servent *getservbyname(const char *name, const char *protocol)
{
	if (name == nullptr) {
		return nullptr;
	}
	const auto port = qos::posix::services::port_of(name);
	if (!port) {
		return nullptr;
	}
	const auto known = qos::posix::services::name_of(*port);
	if (known != name) {
		return nullptr;	// a number, not a name
	}
	return qos::posix::names::detail::service_entry(known, *port, protocol);
}

struct servent *getservbyport(const int port, const char *protocol)
{
	const auto host_port = ntohs(static_cast<std::uint16_t>(port));
	const auto known = qos::posix::services::name_of(host_port);
	return known.empty() ? nullptr : qos::posix::names::detail::service_entry(known, host_port, protocol);
}

struct protoent *getprotobyname(const char *name)
{
	namespace detail = qos::posix::names::detail;
	for (const auto &protocol : detail::PROTOCOLS) {
		if (name != nullptr && std::string_view{name} == protocol.name) {
			return detail::protocol_entry(protocol);
		}
	}
	return nullptr;
}

struct protoent *getprotobynumber(const int number)
{
	namespace detail = qos::posix::names::detail;
	for (const auto &protocol : detail::PROTOCOLS) {
		if (protocol.number == number) {
			return detail::protocol_entry(protocol);
		}
	}
	return nullptr;
}

// QOS has no version number yet: release "0"; the node is the host name
// (etc/hostname)
int uname(struct utsname *name)
{
	namespace detail = qos::posix::names::detail;
	if (name == nullptr) {
		errno = EFAULT;
		return -1;
	}
	*name = {};
	detail::copy_text("QOS", name->sysname, sizeof(name->sysname));
	if (!detail::copy_text(detail::hostname(), name->nodename, sizeof(name->nodename))) {
		detail::copy_text("qos", name->nodename, sizeof(name->nodename));
	}
	detail::copy_text("0", name->release, sizeof(name->release));
	detail::copy_text("QOS", name->version, sizeof(name->version));
	detail::copy_text("i686", name->machine, sizeof(name->machine));
	return 0;
}

// QOS names its network interfaces to no program yet: none is found
unsigned int if_nametoindex(const char *)
{
	errno = ENXIO;
	return 0;
}

char *if_indextoname(unsigned int, char *)
{
	errno = ENXIO;
	return nullptr;
}
