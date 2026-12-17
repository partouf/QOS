// Host test of the netstack protocol layer (Src/modules/netstack): built
// with the host compiler, the module's files unchanged (tools/tests/run.sh).
#include "arp.h"
#include "checksum.h"
#include "ethernet.h"
#include "icmp.h"
#include "ipv4.h"
#include "neighbours.h"
#include "settings_file.h"
#include "udp.h"

#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

int checks = 0;
int failed = 0;

void check(const bool ok, const char *what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}

template <typename... Values>
std::vector<std::byte> bytes_of(const Values... values)
{
	return {static_cast<std::byte>(values)...};
}

// The textbook header (Wikipedia, "IPv4 header checksum"): checksum B861
const auto TEXTBOOK = bytes_of(0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11, 0xB8, 0x61, 0xC0, 0xA8, 0x00,
	0x01, 0xC0, 0xA8, 0x00, 0xC7);

// Computed independently (Python, RFC 768): 192.168.1.10:51234 -> 8.8.8.8:53,
// payload "QOS-DNS?x" (odd length), checksum B1A7
const auto REFERENCE_UDP = bytes_of(0xC8, 0x22, 0x00, 0x35, 0x00, 0x11, 0xB1, 0xA7, 0x51, 0x4F, 0x53, 0x2D, 0x44, 0x4E,
	0x53, 0x3F, 0x78);

void test_ipv4()
{
	namespace ipv4 = netstack::ipv4;
	// the textbook header, with its 0x73 - 20 bytes of payload
	auto packet = TEXTBOOK;
	packet.resize(0x73, std::byte{0xAB});
	const auto read = ipv4::read(packet);
	check(read.has_value(), "ipv4: textbook packet read");
	if (read) {
		check(read->source == ipv4::Address{192, 168, 0, 1}, "ipv4: source");
		check(read->destination == ipv4::Address{192, 168, 0, 199}, "ipv4: destination");
		check(read->protocol == ipv4::Protocol::UDP, "ipv4: protocol");
		check(read->ttl == 64, "ipv4: ttl");
		check(read->payload.size() == 0x73 - 20 && read->payload.data() == packet.data() + 20, "ipv4: payload");
	}
	// writing the same header gives the same bytes, checksum included
	std::vector<std::byte> written(0x73);
	check(ipv4::write_header(written, {.source = {192, 168, 0, 1}, .destination = {192, 168, 0, 199},
		.protocol = ipv4::Protocol::UDP, .ttl = 64, .identification = 0}), "ipv4: write_header");
	check(std::memcmp(written.data(), TEXTBOOK.data(), 20) == 0, "ipv4: written header == textbook (checksum B861)");
	// Ethernet padding after the packet: the total length decides
	auto padded = packet;
	padded.resize(0x73 + 10);
	const auto read_padded = ipv4::read(padded);
	check(read_padded && read_padded->payload.size() == 0x73 - 20, "ipv4: padding ignored");
	// options: IHL 6, 4 bytes of options, the payload after them
	auto with_options = TEXTBOOK;
	with_options[0] = std::byte{0x46};
	with_options.insert(with_options.begin() + 20, 4, std::byte{0x01});	// NOPs
	with_options.resize(0x73, std::byte{0xCD});
	with_options[10] = with_options[11] = std::byte{0};
	{
		netstack::Checksum sum;
		sum.add(std::span{with_options}.first(24));
		const auto value = sum.result();
		with_options[10] = static_cast<std::byte>(value >> 8);
		with_options[11] = static_cast<std::byte>(value);
	}
	const auto read_options = ipv4::read(with_options);
	check(read_options && read_options->payload.size() == 0x73 - 24 && read_options->payload[0] == std::byte{0xCD},
		"ipv4: options skipped");
	// refusals
	const auto refusal = [](std::vector<std::byte> bytes) {
		const auto result = ipv4::read(bytes);
		return result ? static_cast<ipv4::Refusal>(0xFF) : result.error();
	};
	check(refusal(bytes_of(0x45, 0x00)) == ipv4::Refusal::TOO_SHORT, "ipv4: too short");
	auto damaged = packet;
	damaged[15] ^= std::byte{1};
	check(refusal(damaged) == ipv4::Refusal::BAD_CHECKSUM, "ipv4: bad checksum");
	auto version6 = packet;
	version6[0] = std::byte{0x65};
	check(refusal(version6) == ipv4::Refusal::NOT_VERSION_4, "ipv4: version 6");
	auto short_ihl = packet;
	short_ihl[0] = std::byte{0x44};
	check(refusal(short_ihl) == ipv4::Refusal::BAD_HEADER_LENGTH, "ipv4: IHL 4");
	auto truncated = packet;
	truncated.resize(0x60);
	check(refusal(truncated) == ipv4::Refusal::BAD_TOTAL_LENGTH, "ipv4: shorter than its total length");
	std::vector<std::byte> fragment(0x73);
	check(ipv4::write_header(fragment, {.source = {1, 2, 3, 4}, .destination = {5, 6, 7, 8},
		.protocol = ipv4::Protocol::UDP}), "ipv4: write for fragment");
	fragment[6] = std::byte{0x20};	// more fragments (and no longer "don't fragment")
	fragment[10] = fragment[11] = std::byte{0};
	{
		netstack::Checksum sum;
		sum.add(std::span{fragment}.first(20));
		const auto value = sum.result();
		fragment[10] = static_cast<std::byte>(value >> 8);
		fragment[11] = static_cast<std::byte>(value);
	}
	check(refusal(fragment) == ipv4::Refusal::FRAGMENT, "ipv4: fragment");
	std::vector<std::byte> tiny(10);
	check(!ipv4::write_header(tiny, {}), "ipv4: write_header refuses a buffer below a header");
	check(ipv4::Address{10, 0, 2, 15}.value() == 0x0A00020F && ipv4::Address{10, 0, 2, 15}.octet(3) == 15,
		"ipv4: Address value and octets");
}

void test_udp()
{
	namespace ipv4 = netstack::ipv4;
	namespace udp = netstack::udp;
	const udp::Endpoint client{{192, 168, 1, 10}, udp::Port{51234}};
	const udp::Endpoint server{{8, 8, 8, 8}, udp::Port{53}};
	// a whole packet, built as a sender would: payload first, then the headers in front
	const char text[] = "QOS-DNS?x";
	const std::uint32_t payload_size = sizeof(text) - 1;
	std::vector<std::byte> packet(ipv4::HEADER_SIZE + udp::HEADER_SIZE + payload_size);
	std::memcpy(packet.data() + ipv4::HEADER_SIZE + udp::HEADER_SIZE, text, payload_size);
	const auto datagram_bytes = std::span{packet}.subspan(ipv4::HEADER_SIZE);
	check(udp::write_header(datagram_bytes, client, server), "udp: write_header");
	check(datagram_bytes.size() == REFERENCE_UDP.size()
		&& std::memcmp(datagram_bytes.data(), REFERENCE_UDP.data(), REFERENCE_UDP.size()) == 0,
		"udp: written datagram == independent reference (checksum B1A7)");
	check(ipv4::write_header(packet, {.source = client.address, .destination = server.address,
		.protocol = ipv4::Protocol::UDP}), "udp: ipv4 header");
	// and read back through both layers
	const auto read_packet = ipv4::read(packet);
	check(read_packet.has_value(), "udp: packet read");
	if (read_packet) {
		const auto datagram = udp::read(*read_packet);
		check(datagram.has_value(), "udp: datagram read");
		if (datagram) {
			check(datagram->source == client && datagram->destination == server, "udp: endpoints");
			check(datagram->payload.size() == payload_size
				&& std::memcmp(datagram->payload.data(), text, payload_size) == 0, "udp: payload");
		}
	}
	// refusals
	const auto refusal = [](const ipv4::Packet &from) {
		const auto result = udp::read(from);
		return result ? static_cast<udp::Refusal>(0xFF) : result.error();
	};
	ipv4::Packet carried{.source = client.address, .destination = server.address, .protocol = ipv4::Protocol::UDP,
		.payload = REFERENCE_UDP};
	check(udp::read(carried).has_value(), "udp: reference datagram read");
	auto damaged = REFERENCE_UDP;
	damaged[9] ^= std::byte{1};
	carried.payload = damaged;
	check(refusal(carried) == udp::Refusal::BAD_CHECKSUM, "udp: bad checksum");
	auto wrong_address = carried;
	wrong_address.payload = REFERENCE_UDP;
	wrong_address.destination = ipv4::Address{8, 8, 4, 4};
	check(refusal(wrong_address) == udp::Refusal::BAD_CHECKSUM, "udp: checksum covers the addresses");
	auto no_checksum = damaged;
	no_checksum[6] = no_checksum[7] = std::byte{0};
	carried.payload = no_checksum;
	check(udp::read(carried).has_value(), "udp: checksum 0 (none) accepted");
	auto too_long = REFERENCE_UDP;
	too_long[5] = std::byte{0x20};
	carried.payload = too_long;
	check(refusal(carried) == udp::Refusal::BAD_LENGTH, "udp: length past the packet");
	carried.payload = std::span{REFERENCE_UDP}.first(5);
	check(refusal(carried) == udp::Refusal::TOO_SHORT, "udp: too short");
	carried.payload = REFERENCE_UDP;
	carried.protocol = ipv4::Protocol::TCP;
	check(refusal(carried) == udp::Refusal::NOT_UDP, "udp: not UDP");
}

// Captured from QEMU's user network (filter-dump): an ARP request from the
// e1000 (52:54:00:12:34:56, 10.0.2.15) for 10.0.2.2, and slirp's reply,
// padded to 64 bytes
const auto CAPTURED_REQUEST = bytes_of(0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x52, 0x54, 0x00, 0x12, 0x34, 0x56, 0x08,
	0x06, 0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01, 0x52, 0x54, 0x00, 0x12, 0x34, 0x56, 0x0A, 0x00, 0x02, 0x0F, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x02, 0x02);
const auto CAPTURED_REPLY = bytes_of(0x52, 0x54, 0x00, 0x12, 0x34, 0x56, 0x52, 0x55, 0x0A, 0x00, 0x02, 0x02, 0x08,
	0x06, 0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x02, 0x52, 0x55, 0x0A, 0x00, 0x02, 0x02, 0x0A, 0x00, 0x02, 0x02, 0x52,
	0x54, 0x00, 0x12, 0x34, 0x56, 0x0A, 0x00, 0x02, 0x0F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00);
constexpr qos::net::MacAddress OWN_MAC{{0x52, 0x54, 0x00, 0x12, 0x34, 0x56}};
constexpr qos::net::MacAddress GATEWAY_MAC{{0x52, 0x55, 0x0A, 0x00, 0x02, 0x02}};
constexpr netstack::ipv4::Address OWN_ADDRESS{10, 0, 2, 15};
constexpr netstack::ipv4::Address GATEWAY{10, 0, 2, 2};

void test_ethernet()
{
	namespace ethernet = netstack::ethernet;
	const auto frame = ethernet::read(CAPTURED_REPLY);
	check(frame.has_value(), "ethernet: captured reply read");
	if (frame) {
		check(frame->destination == OWN_MAC && frame->source == GATEWAY_MAC, "ethernet: MACs");
		check(frame->type == ethernet::EtherType::ARP, "ethernet: EtherType ARP");
		check(frame->payload.size() == 64 - 14 && frame->payload.data() == CAPTURED_REPLY.data() + 14,
			"ethernet: payload (padding included)");
	}
	std::vector<std::byte> written(42);
	check(ethernet::write_header(written, {.destination = qos::net::BROADCAST_MAC, .source = OWN_MAC,
		.type = ethernet::EtherType::ARP}), "ethernet: write_header");
	check(std::memcmp(written.data(), CAPTURED_REQUEST.data(), 14) == 0, "ethernet: written header == captured");
	check(!ethernet::read(bytes_of(1, 2, 3)) && ethernet::read(bytes_of(1, 2, 3)).error() == ethernet::Refusal::TOO_SHORT,
		"ethernet: too short");
	std::vector<std::byte> jumbo(14 + 1501);
	check(!ethernet::read(jumbo) && ethernet::read(jumbo).error() == ethernet::Refusal::TOO_LONG, "ethernet: too long");
	check(!ethernet::write_header(jumbo, {}), "ethernet: write_header refuses too long");
}

void test_arp()
{
	namespace arp = netstack::arp;
	// the captured reply, read from its frame's payload (with the padding after it)
	const auto reply = arp::read(std::span{CAPTURED_REPLY}.subspan(14));
	check(reply.has_value(), "arp: captured reply read");
	if (reply) {
		check(reply->operation == arp::Operation::REPLY, "arp: operation reply");
		check(reply->sender_mac == GATEWAY_MAC && reply->sender_address == GATEWAY, "arp: sender");
		check(reply->target_mac == OWN_MAC && reply->target_address == OWN_ADDRESS, "arp: target");
	}
	// the request we build is byte for byte the captured one
	std::vector<std::byte> request_frame(14 + arp::SIZE);
	check(netstack::ethernet::write_header(request_frame, {.destination = qos::net::BROADCAST_MAC, .source = OWN_MAC,
		.type = netstack::ethernet::EtherType::ARP}), "arp: frame header");
	check(arp::write(std::span{request_frame}.subspan(14), arp::request(OWN_MAC, OWN_ADDRESS, GATEWAY)), "arp: write");
	check(request_frame.size() == CAPTURED_REQUEST.size()
		&& std::memcmp(request_frame.data(), CAPTURED_REQUEST.data(), request_frame.size()) == 0,
		"arp: written request == captured request");
	// answering: a request for us gets the reply slirp would expect
	const auto asked = arp::read(std::span{CAPTURED_REQUEST}.subspan(14));
	check(asked.has_value(), "arp: captured request read");
	if (asked) {
		const auto answered = arp::answer(*asked, GATEWAY_MAC, GATEWAY);
		check(answered.has_value(), "arp: request for us answered");
		if (answered) {
			std::vector<std::byte> answer_bytes(arp::SIZE);
			check(arp::write(answer_bytes, *answered), "arp: write answer");
			check(std::memcmp(answer_bytes.data(), CAPTURED_REPLY.data() + 14, arp::SIZE) == 0,
				"arp: our answer == slirp's reply");
		}
		check(!arp::answer(*asked, OWN_MAC, OWN_ADDRESS).has_value(), "arp: request for another address unanswered");
	}
	if (reply) {
		check(!arp::answer(*reply, OWN_MAC, OWN_ADDRESS).has_value(), "arp: a reply is not answered");
	}
	// refusals
	check(arp::read(std::span{CAPTURED_REPLY}.subspan(14, 20)).error() == arp::Refusal::TOO_SHORT, "arp: too short");
	auto other_hardware = CAPTURED_REPLY;
	other_hardware[15] = std::byte{6};	// IEEE 802
	check(arp::read(std::span{other_hardware}.subspan(14)).error() == arp::Refusal::NOT_ETHERNET_IPV4,
		"arp: other hardware type");
	auto other_operation = CAPTURED_REPLY;
	other_operation[21] = std::byte{3};	// RARP request
	check(arp::read(std::span{other_operation}.subspan(14)).error() == arp::Refusal::UNKNOWN_OPERATION,
		"arp: unknown operation");
	std::vector<std::byte> small(10);
	check(!arp::write(small, *asked), "arp: write refuses a short buffer");
}

void test_neighbours()
{
	namespace ipv4 = netstack::ipv4;
	netstack::Neighbours neighbours;
	check(!neighbours.find(GATEWAY).has_value(), "neighbours: unknown at first");
	neighbours.remember(GATEWAY, GATEWAY_MAC);
	check(neighbours.find(GATEWAY) == GATEWAY_MAC, "neighbours: remembered");
	neighbours.remember(GATEWAY, OWN_MAC);
	check(neighbours.find(GATEWAY) == OWN_MAC, "neighbours: corrected");
	// fill it: the gateway (used most recently) stays, the oldest goes
	for (std::uint8_t i = 1; i < netstack::Neighbours::CAPACITY; ++i) {
		neighbours.remember(ipv4::Address{10, 0, 3, i}, qos::net::MacAddress{{2, 0, 0, 0, 0, i}});
	}
	check(neighbours.has(GATEWAY) && neighbours.has(ipv4::Address{10, 0, 3, 1}), "neighbours: full, all there");
	check(neighbours.find(GATEWAY).has_value(), "neighbours: gateway used again");
	neighbours.remember(ipv4::Address{10, 0, 4, 1}, GATEWAY_MAC);
	check(!neighbours.has(ipv4::Address{10, 0, 3, 1}), "neighbours: the one used longest ago made room");
	check(neighbours.has(GATEWAY) && neighbours.has(ipv4::Address{10, 0, 4, 1}), "neighbours: the rest stays");
	check(neighbours.find(ipv4::Address{10, 0, 3, 15}) == qos::net::MacAddress{{2, 0, 0, 0, 0, 15}},
		"neighbours: others intact");
}

void test_parse_address()
{
	namespace ipv4 = netstack::ipv4;
	check(ipv4::parse_address("10.0.2.15") == ipv4::Address{10, 0, 2, 15}, "parse_address: 10.0.2.15");
	check(ipv4::parse_address("255.255.255.255") == ipv4::BROADCAST, "parse_address: broadcast");
	for (const auto bad : {"", "10.0.2", "10.0.2.15.1", "10.0.2.256", "10..2.15", "10.0.2.x", "10.0.2.15 ", "-1.0.0.0", ".1.2.3"}) {
		check(!ipv4::parse_address(bad).has_value(), "parse_address: refuses a bad form");
	}
}

void test_settings_file()
{
	namespace ipv4 = netstack::ipv4;
	namespace settings = netstack::settings_file;
	const auto entry = settings::read_line("e1000 0 10.0.2.15/24 gateway 10.0.2.2");
	check(entry && *entry && (*entry)->driver == "e1000" && (*entry)->device == 0
		&& (*entry)->address == ipv4::Address{10, 0, 2, 15} && (*entry)->prefix_length == 24
		&& (*entry)->gateway == ipv4::Address{10, 0, 2, 2}, "settings: a full line");
	const auto no_gateway = settings::read_line("\te1000   1\t192.168.7.2/16   # the second card");
	check(no_gateway && *no_gateway && (*no_gateway)->device == 1 && (*no_gateway)->prefix_length == 16
		&& (*no_gateway)->gateway == ipv4::ANY, "settings: tabs, no gateway, a comment");
	for (const auto empty : {"", "   ", "# only a comment", "\t# indented comment"}) {
		const auto result = settings::read_line(empty);
		check(result && !*result, "settings: blank or comment gives nothing");
	}
	const auto error_of = [](const std::string_view line) {
		const auto result = settings::read_line(line);
		return result ? static_cast<settings::Error>(0xFF) : result.error();
	};
	check(error_of("e1000 0") == settings::Error::MISSING_WORDS, "settings: missing words");
	check(error_of("averyveryverylongname 0 10.0.2.15/24") == settings::Error::BAD_DRIVER, "settings: driver too long");
	check(error_of("e1000 x 10.0.2.15/24") == settings::Error::BAD_DEVICE, "settings: bad device");
	check(error_of("e1000 0 10.0.2.15") == settings::Error::BAD_ADDRESS, "settings: no prefix");
	check(error_of("e1000 0 10.0.2/24") == settings::Error::BAD_ADDRESS, "settings: bad address");
	check(error_of("e1000 0 10.0.2.15/33") == settings::Error::BAD_PREFIX, "settings: prefix 33");
	check(error_of("e1000 0 10.0.2.15/") == settings::Error::BAD_PREFIX, "settings: empty prefix");
	check(error_of("e1000 0 10.0.2.15/24 gateway") == settings::Error::BAD_GATEWAY, "settings: gateway without address");
	check(error_of("e1000 0 10.0.2.15/24 gateway 10.0.2") == settings::Error::BAD_GATEWAY, "settings: bad gateway");
	check(error_of("e1000 0 10.0.2.15/24 mtu 1500") == settings::Error::UNEXPECTED_WORD, "settings: unexpected word");
	check(error_of("e1000 0 10.0.2.15/24 gateway 10.0.2.2 extra") == settings::Error::UNEXPECTED_WORD,
		"settings: word after the gateway");
	// lines: \n and \r\n, a last line without one
	std::string_view rest = "first\r\nsecond\n\nlast";
	check(settings::next_line(rest) == "first" && settings::next_line(rest) == "second" && settings::next_line(rest).empty()
		&& settings::next_line(rest) == "last" && rest.empty(), "settings: next_line");
}

void test_icmp()
{
	namespace icmp = netstack::icmp;
	namespace ipv4 = netstack::ipv4;
	// identifier 1, sequence number 2, "abc" (an odd length)
	auto request = bytes_of(8, 0, 0, 0, 0, 1, 0, 2, 'a', 'b', 'c');
	const auto packet_of = [&request](const ipv4::Protocol protocol) {
		return ipv4::Packet{.source = {10, 0, 2, 2}, .destination = {10, 0, 2, 15}, .protocol = protocol, .payload = request};
	};
	check(!icmp::is_echo_request(packet_of(ipv4::Protocol::ICMP)), "icmp: wrong checksum");
	// 0800 + 0001 + 0002 + 6162 + 6300 = CC65, its complement 339A
	request[2] = std::byte{0x33};
	request[3] = std::byte{0x9A};
	check(icmp::is_echo_request(packet_of(ipv4::Protocol::ICMP)), "icmp: an echo request");
	check(!icmp::is_echo_request(packet_of(ipv4::Protocol::UDP)), "icmp: another protocol");
	std::vector<std::byte> reply(request.size());
	check(icmp::write_echo_reply(reply, request), "icmp: the reply written");
	check(reply == bytes_of(0, 0, 0x3B, 0x9A, 0, 1, 0, 2, 'a', 'b', 'c'), "icmp: the reply's bytes");
	auto answer = packet_of(ipv4::Protocol::ICMP);
	answer.payload = reply;
	check(!icmp::is_echo_request(answer), "icmp: a reply isn't answered");
	reply.pop_back();
	check(!icmp::write_echo_reply(reply, request), "icmp: no room for the reply");
	request.resize(icmp::HEADER_SIZE - 1);
	check(!icmp::is_echo_request(packet_of(ipv4::Protocol::ICMP)), "icmp: shorter than a header");
}

} // namespace

int main()
{
	test_ipv4();
	test_udp();
	test_icmp();
	test_ethernet();
	test_arp();
	test_neighbours();
	test_parse_address();
	test_settings_file();
	std::printf("netstack: %d checks, %d failed\n", checks, failed);
	return failed;
}
