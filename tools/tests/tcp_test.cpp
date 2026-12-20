// Host test of TCP's pure pieces in netstack (Src/modules/netstack):
// sequence numbers, the carrying checksum, segments against real captured
// ones, the RTO estimator, the byte ring and the settings reader
// (tools/tests/run.sh).
#include "tcp/byte_ring.h"
#include "ip/checksum.h"
#include "ip/ipv4.h"
#include "tcp/tcp_segment.h"
#include "tcp/tcp_sequence.h"
#include "tcp/tcp_settings.h"
#include "tcp/tcp_timer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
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

std::vector<std::byte> bytes_of_hex(const char *hex)
{
	std::vector<std::byte> bytes;
	for (std::size_t i = 0; hex[i] != '\0' && hex[i + 1] != '\0'; i += 2) {
		const auto digit = [](const char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
		bytes.push_back(static_cast<std::byte>(digit(hex[i]) << 4 | digit(hex[i + 1])));
	}
	return bytes;
}

// Captured from QEMU's user network (filter-dump): slirp's SYN to the guest
// for a host connection through hostfwd (10.0.2.2:45160 -> 10.0.2.15:5577,
// MSS 1460), the Ethernet frame with its padding
const auto SLIRP_SYN_FRAME = bytes_of_hex("52540012345652550a00020208004500002c00000000400662bc0a0002020a00020fb06815c9"
	"001a5e01000000006002ffff5bc90000020405b40000");

// Captured on a veth pair in a network namespace (offloading off, so the
// checksums are Linux's): Linux 6's SYN from 10.9.0.1:43494 to
// 10.9.0.2:8080 with MSS, SACK permitted, timestamps, NOP and window scale
const auto LINUX_SYN_FRAME = bytes_of_hex("02000000000232df7cf784cd08004500003c267d40004006002b0a0900010a090002a9e6"
	"1f90264620e500000000a002a5649fa30000020405b40402080a1292cbaa000000000103030c");

constexpr std::uint32_t ETHERNET_HEADER = 14;

void test_sequence()
{
	using netstack::tcp::SequenceNumber;
	const SequenceNumber high{0xFFFFFFF0};
	const SequenceNumber wrapped = high + 0x20;
	check(wrapped.value() == 0x10, "sequence: addition wraps");
	check(high < wrapped && wrapped > high && high <= wrapped && !(wrapped < high), "sequence: compared across the wrap");
	check(wrapped - high == 0x20, "sequence: distance across the wrap");
	check(wrapped - 0x20 == high, "sequence: subtraction wraps back");
	check(SequenceNumber{5} <= SequenceNumber{5} && SequenceNumber{5} >= SequenceNumber{5}, "sequence: equal is <= and >=");
	check(SequenceNumber{0} < SequenceNumber{0x7FFFFFFF} && SequenceNumber{0x80000001} < SequenceNumber{0},
		"sequence: half the space either way");
	check(netstack::tcp::is_in_window(SequenceNumber{0x5}, high, 0x20), "window: inside across the wrap");
	check(!netstack::tcp::is_in_window(wrapped, high, 0x20), "window: its end is outside");
	check(netstack::tcp::is_in_window(high, high, 1) && !netstack::tcp::is_in_window(high, high, 0),
		"window: start inside, an empty window holds nothing");
	auto counter = high;
	counter += 0x10;
	check(counter.value() == 0, "sequence: += wraps to 0");
}

void test_checksum()
{
	std::vector<std::byte> data(301);
	for (std::size_t i = 0; i < data.size(); ++i) {
		data[i] = static_cast<std::byte>(i * 37 + 11);
	}
	netstack::Checksum whole;
	whole.add(data);
	const auto expected = whole.result();
	bool every_split = true;
	for (std::size_t split = 0; split <= data.size(); ++split) {
		for (std::size_t second = split; second <= data.size(); second += 7) {
			netstack::Checksum pieces;
			pieces.add(std::span{data}.first(split));
			pieces.add(std::span{data}.subspan(split, second - split));
			pieces.add(std::span{data}.subspan(second));
			every_split = every_split && pieces.result() == expected;
		}
	}
	check(every_split, "checksum: three pieces at every split equal the whole");
	bool copied_equal = true;
	for (std::size_t split = 0; split <= data.size(); split += 3) {
		std::vector<std::byte> copy(data.size());
		netstack::Checksum sum;
		sum.add_copied(std::span{copy}.first(split), std::span{data}.first(split));
		sum.add_copied(std::span{copy}.subspan(split), std::span{data}.subspan(split));
		copied_equal = copied_equal && sum.result() == expected && copy == data;
	}
	check(copied_equal, "checksum: add_copied copies and sums as add");
	netstack::Checksum header;
	header.add(std::span{data}.first(40));
	netstack::Checksum payload;
	payload.add(std::span{data}.subspan(40, 13));
	payload.add(std::span{data}.subspan(53));
	header.add(payload);
	check(header.result() == expected, "checksum: a payload's sum added to a header's");
	netstack::Checksum words;
	words.add(std::span{data}.first(3));
	words.add16(0x1234);
	words.add32(0x56789ABC);
	const auto tail = std::vector<std::byte>{data[0], data[1], data[2], std::byte{0x12}, std::byte{0x34}, std::byte{0x56},
		std::byte{0x78}, std::byte{0x9A}, std::byte{0xBC}};
	netstack::Checksum reference;
	reference.add(tail);
	check(words.result() == reference.result(), "checksum: add16 and add32 after an odd byte");
}

void test_segments()
{
	namespace ipv4 = netstack::ipv4;
	namespace tcp = netstack::tcp;
	const auto slirp_packet = ipv4::read(std::span{SLIRP_SYN_FRAME}.subspan(ETHERNET_HEADER));
	check(slirp_packet.has_value(), "segment: slirp's packet read");
	if (slirp_packet) {
		const auto syn = tcp::read(*slirp_packet);
		check(syn.has_value(), "segment: slirp's SYN read (checksum right)");
		if (syn) {
			check(syn->source == tcp::Endpoint{{10, 0, 2, 2}, tcp::Port{45160}}
				&& syn->destination == tcp::Endpoint{{10, 0, 2, 15}, tcp::Port{5577}}, "segment: slirp's endpoints");
			check(syn->header.sequence == tcp::SequenceNumber{0x001A5E01}, "segment: slirp's sequence number");
			check(syn->header.flags == tcp::Flags{tcp::Flag::SYN}, "segment: slirp's flags");
			check(syn->header.window == 0xFFFF && syn->header.mss == 1460, "segment: slirp's window and MSS");
			check(syn->payload.empty() && syn->length() == 1, "segment: a SYN takes one sequence number");
			// written back: byte for byte the captured one
			std::vector<std::byte> written(tcp::header_size(syn->header));
			check(tcp::write_header(written, syn->header, syn->source.address, syn->destination.address),
				"segment: write slirp's SYN");
			check(written.size() == 24 && std::memcmp(written.data(), slirp_packet->payload.data(), 24) == 0,
				"segment: written SYN == captured, checksum 5BC9 included");
		}
	}
	const auto linux_packet = ipv4::read(std::span{LINUX_SYN_FRAME}.subspan(ETHERNET_HEADER));
	check(linux_packet.has_value(), "segment: Linux's packet read");
	if (linux_packet) {
		const auto syn = tcp::read(*linux_packet);
		check(syn.has_value(), "segment: Linux's SYN read (options skipped, checksum right)");
		if (syn) {
			check(syn->header.source_port == tcp::Port{43494} && syn->header.destination_port == tcp::Port{8080},
				"segment: Linux's ports");
			check(syn->header.sequence == tcp::SequenceNumber{0x264620E5} && syn->header.flags == tcp::Flags{tcp::Flag::SYN},
				"segment: Linux's sequence number and flags");
			check(syn->header.mss == 1460 && syn->header.window == 0xA564, "segment: Linux's MSS among its options");
			check(syn->header.window_scale == 12, "segment: Linux's window scale among its options");
			check(syn->payload.empty(), "segment: options are not payload");
		}
		// refusals
		const auto refusal_of = [&](std::vector<std::byte> tcp_bytes) {
			ipv4::Packet packet = *linux_packet;
			packet.payload = tcp_bytes;
			const auto result = tcp::read(packet);
			return result ? static_cast<tcp::Refusal>(0xFF) : result.error();
		};
		const std::vector<std::byte> original(linux_packet->payload.begin(), linux_packet->payload.end());
		auto damaged = original;
		damaged[4] ^= std::byte{1};
		check(refusal_of(damaged) == tcp::Refusal::BAD_CHECKSUM, "segment: bad checksum");
		check(refusal_of(std::vector<std::byte>(original.begin(), original.begin() + 19)) == tcp::Refusal::TOO_SHORT,
			"segment: too short");
		auto long_offset = original;
		long_offset[12] = std::byte{0xF0};
		check(refusal_of(long_offset) == tcp::Refusal::BAD_HEADER_LENGTH, "segment: data offset past the bytes");
		auto short_offset = original;
		short_offset[12] = std::byte{0x40};
		check(refusal_of(short_offset) == tcp::Refusal::BAD_HEADER_LENGTH, "segment: data offset below 5");
		// option faults are found before the checksum is: no need to correct it
		auto bad_mss = original;
		bad_mss[21] = std::byte{3};
		// the checksum is checked first: make it right again for the option test
		{
			bad_mss[16] = bad_mss[17] = std::byte{0};
			auto sum = ipv4::pseudo_header_sum(linux_packet->source, linux_packet->destination, ipv4::Protocol::TCP,
				static_cast<std::uint16_t>(bad_mss.size()));
			sum.add(bad_mss);
			const auto value = sum.result();
			bad_mss[16] = static_cast<std::byte>(value >> 8);
			bad_mss[17] = static_cast<std::byte>(value);
		}
		check(refusal_of(bad_mss) == tcp::Refusal::BAD_OPTION, "segment: an MSS option of length 3");
		ipv4::Packet udp_packet = *linux_packet;
		udp_packet.protocol = ipv4::Protocol::UDP;
		check(!tcp::read(udp_packet) && tcp::read(udp_packet).error() == tcp::Refusal::NOT_TCP, "segment: not TCP");
	}
	// a data segment, its payload summed while copied in, read back
	const tcp::Header header{.source_port = tcp::Port{23}, .destination_port = tcp::Port{50000},
		.sequence = tcp::SequenceNumber{0xFFFFFFFE}, .acknowledgement = tcp::SequenceNumber{1234},
		.flags = tcp::Flags{tcp::Flag::ACK} | tcp::Flag::PSH, .window = 16384, .urgent_pointer = 0, .mss = std::nullopt};
	const char text[] = "hello, odd";
	std::vector<std::byte> segment(tcp::HEADER_SIZE + sizeof(text) - 1);
	netstack::Checksum payload_sum;
	payload_sum.add_copied(std::span{segment}.subspan(tcp::HEADER_SIZE), std::as_bytes(std::span{text}.first(sizeof(text) - 1)));
	const ipv4::Address from{10, 0, 2, 15};
	const ipv4::Address to{10, 0, 2, 2};
	check(tcp::write_header(segment, header, from, to, payload_sum), "segment: write with the payload's sum");
	auto summed_here = segment;
	check(tcp::write_header(summed_here, header, from, to), "segment: write summing the payload");
	check(summed_here == segment, "segment: either way the same checksum");
	const ipv4::Packet carried{.source = from, .destination = to, .protocol = ipv4::Protocol::TCP, .payload = segment};
	const auto read_back = tcp::read(carried);
	check(read_back.has_value(), "segment: data segment read back");
	if (read_back) {
		check(read_back->header.sequence == header.sequence && read_back->header.acknowledgement == header.acknowledgement
			&& read_back->header.flags == header.flags && read_back->header.window == 16384 && !read_back->header.mss,
			"segment: header read back");
		check(read_back->payload.size() == sizeof(text) - 1 && read_back->length() == sizeof(text) - 1,
			"segment: payload read back");
	}
	std::vector<std::byte> tiny(10);
	check(!tcp::write_header(tiny, header, from, to), "segment: write refuses less than a header");
}

void test_timer()
{
	netstack::tcp::RtoEstimator rto{{.initial = 1000, .min = 200, .max = 60000}};
	check(rto.rto() == 1000 && !rto.has_sample(), "rto: 1 s before any sample (RFC 6298 2.1)");
	rto.on_sample(100);
	check(rto.smoothed_round_trip() == 100 && rto.round_trip_variation() == 50, "rto: first sample: SRTT R, RTTVAR R/2");
	check(rto.rto() == 300, "rto: SRTT + 4 RTTVAR (2.2)");
	rto.on_sample(100);
	check(rto.smoothed_round_trip() == 100 && rto.rto() == 250, "rto: RTTVAR 3/4, SRTT 7/8 (2.3)");
	for (int i = 0; i < 50; ++i) {
		rto.on_sample(10);
	}
	check(rto.rto() == 200, "rto: never below min_rto (2.4)");
	rto.back_off();
	check(rto.rto() == 400, "rto: doubled on expiry (5.5)");
	for (int i = 0; i < 20; ++i) {
		rto.back_off();
	}
	check(rto.rto() == 60000, "rto: at most max_rto (2.5)");
	rto.on_sample(10);
	check(rto.rto() == 200, "rto: a new sample ends the back-off");
	rto.on_sample(5000);
	check(rto.rto() > 5000, "rto: a slow sample raises it at once");
	netstack::tcp::RtoEstimator syn{{.initial = 1000, .min = 200, .max = 60000}};
	syn.back_off();
	syn.set_rto(3000);
	check(syn.rto() == 3000 && !syn.has_sample(), "rto: 3 s after a retransmitted SYN (5.7)");
	syn.set_rto(100000);
	check(syn.rto() == 60000, "rto: set within the limits");
}

void test_ring()
{
	std::array<std::byte, 8> buffer{};
	netstack::ByteRing ring{buffer};
	const auto bytes = [](std::initializer_list<int> values) {
		std::vector<std::byte> result;
		for (const auto value : values) {
			result.push_back(static_cast<std::byte>(value));
		}
		return result;
	};
	check(ring.capacity() == 8 && ring.is_empty() && ring.free() == 8, "ring: empty at first");
	check(ring.write(bytes({1, 2, 3, 4, 5, 6})) == 6 && ring.size() == 6, "ring: write");
	std::array<std::byte, 4> out{};
	check(ring.read(out) == 4 && out[0] == std::byte{1} && out[3] == std::byte{4} && ring.size() == 2, "ring: read");
	check(ring.write(bytes({7, 8, 9, 10, 11, 12, 13})) == 6 && ring.free() == 0, "ring: write wraps, as much as fits");
	check(ring.write(bytes({99})) == 0, "ring: full takes nothing");
	const auto pieces = ring.pieces(1, 6);
	check(pieces[0].size() == 3 && pieces[1].size() == 3 && pieces[0][0] == std::byte{6} && pieces[1][0] == std::byte{9},
		"ring: pieces at the wrap");
	const auto past = ring.pieces(8, 4);
	check(past[0].empty() && past[1].empty(), "ring: pieces past the end are empty");
	std::array<std::byte, 16> all{};
	check(ring.peek(2, all) == 6 && all[0] == std::byte{7} && all[5] == std::byte{12} && ring.size() == 8,
		"ring: peek at an offset, nothing consumed");
	check(ring.peek(9, all) == 0, "ring: peek past the end");
	ring.consume(7);
	check(ring.size() == 1 && ring.read(all) == 1 && all[0] == std::byte{12}, "ring: consume then read the last");
	ring.consume(5);
	check(ring.is_empty(), "ring: consume more than there is");
	check(ring.write(bytes({1, 2, 3, 4, 5, 6, 7, 8})) == 8, "ring: whole again after emptying");
	ring.clear();
	check(ring.is_empty() && ring.free() == 8, "ring: clear");
	ring.clear();
	check(ring.write(bytes({1, 2})) == 2 && ring.place(2, bytes({5, 6, 7, 8})) && ring.size() == 2, "ring: placed after a gap");
	check(!ring.place(2, bytes({5, 6, 7, 8, 9})) && !ring.place(7, bytes({1})), "ring: place past the free room refused");
	std::array<std::byte, 8> joined{};
	check(ring.read(std::span{joined}.first(2)) == 2 && ring.write(bytes({3, 4})) == 2, "ring: emptied, the gap filled");
	ring.extend(4);
	check(ring.read(joined) == 6 && joined[0] == std::byte{3} && joined[5] == std::byte{8}, "ring: what was placed is there");
	// growing: what it holds wraps the end, a piece placed after a gap; all of
	// it in order in the bigger buffer
	ring.clear();
	check(ring.write(bytes({1, 2, 3, 4, 5, 6})) == 6 && ring.read(std::span{joined}.first(5)) == 5
		&& ring.write(bytes({7, 8, 9})) == 3 && ring.place(1, bytes({11, 12})), "ring: before growing (wrapped, a placed piece)");
	std::array<std::byte, 16> bigger{};
	ring.move_to(bigger);
	check(ring.capacity() == 16 && ring.size() == 4 && ring.free() == 12, "ring: grown, what it held");
	check(ring.write(bytes({10})) == 1, "ring: the gap filled after growing");
	ring.extend(2);
	std::array<std::byte, 16> grown{};
	check(ring.read(grown) == 7 && grown[0] == std::byte{6} && grown[3] == std::byte{9} && grown[4] == std::byte{10}
		&& grown[6] == std::byte{12}, "ring: in order after growing, the placed piece kept");
	netstack::ByteRing none;
	check(none.capacity() == 0 && none.write(bytes({1})) == 0 && none.peek(0, all) == 0, "ring: without a buffer");
}

struct SettingsRead {
	netstack::tcp::TcpSettings settings;
	std::vector<qos::config::Problem> problems;
};

SettingsRead read_settings(const std::string_view text)
{
	qos::config::Reader file{text};
	const auto settings = netstack::tcp::read_settings(file);
	return {settings, {file.problems().begin(), file.problems().end()}};
}

void test_settings()
{
	namespace tcp = netstack::tcp;
	const tcp::TcpSettings defaults;
	check(tcp::is_consistent(defaults), "settings: the defaults agree");
	check(read_settings("").settings == defaults && read_settings("").problems.empty(), "settings: empty file");
	check(tcp::setting_descriptions().size() == 20, "settings: twenty settings");
	// every name, each set to a value in its range (its minimum, unless that contradicts)
	std::string all;
	for (const auto &description : tcp::setting_descriptions()) {
		all += std::string{description.name} + " " + std::to_string(defaults.*description.member) + "\n";
	}
	const auto read_all = read_settings(all);
	check(read_all.problems.empty() && read_all.settings == defaults, "settings: every name read");
	const auto changed = read_settings("# a comment\n\n  mss 1200   # smaller\r\ntime_wait\t1000\nmax_connections 4\n"
		"default_backlog 2\nsend_buffer 2048\n");
	check(changed.problems.empty(), "settings: comments, blank lines, tabs, \\r\\n");
	check(changed.settings.mss == 1200 && changed.settings.time_wait == 1000 && changed.settings.max_connections == 4
		&& changed.settings.default_backlog == 2 && changed.settings.send_buffer == 2048
		&& changed.settings.receive_buffer == defaults.receive_buffer, "settings: values set, the rest default");
	const auto problems = read_settings("window_scale 7\nmss\nmss 12x\nmss -5\nmss 1461\nsyn_retries 3 extra\n"
		"min_rto 100\n");
	check(problems.problems.size() == 6, "settings: one problem per bad line");
	if (problems.problems.size() == 6) {
		const auto &found = problems.problems;
		check(found[0] == qos::config::Problem{1, "window_scale: no such setting"}, "settings: unknown name");
		check(found[1] == qos::config::Problem{2, "mss: needs a number from 64 to 1460"}, "settings: missing value");
		check(found[2] == qos::config::Problem{3, "mss: '12x' is no number from 64 to 1460"}, "settings: not a number");
		check(found[3].line == 4 && found[4].line == 5, "settings: outside the range");
		check(found[5].line == 6, "settings: a word after the value");
	}
	check(problems.settings.mss == defaults.mss && problems.settings.syn_retries == defaults.syn_retries
		&& problems.settings.min_rto == 100, "settings: bad lines keep the defaults, good ones count");
	// contradictions: the later line goes back to its default, in either order
	const auto contradicting = read_settings("initial_rto 500\nmin_rto 800\n");
	check(contradicting.problems.size() == 1 && contradicting.problems[0].line == 2
		&& contradicting.problems[0].text == "min_rto: keeps its default, min_rto can't be more than initial_rto",
		"settings: min_rto above initial_rto: the later line is the problem");
	check(contradicting.settings.initial_rto == 500 && contradicting.settings.min_rto == defaults.min_rto,
		"settings: the contradicting one keeps its default");
	const auto reversed = read_settings("min_rto 800\ninitial_rto 500\n");
	check(reversed.problems.size() == 1 && reversed.problems[0].line == 2 && reversed.settings.min_rto == 800
		&& reversed.settings.initial_rto == defaults.initial_rto, "settings: the other order");
	const auto against_default = read_settings("max_rto 500\n");
	check(against_default.problems.size() == 1
		&& against_default.settings.max_rto == defaults.max_rto, "settings: against another's default");
	const auto backlog = read_settings("max_connections 4\n");
	check(backlog.problems.size() == 1 && backlog.settings.max_connections == defaults.max_connections,
		"settings: max_connections below default_backlog");
	const auto both = read_settings("max_connections 4\ndefault_backlog 4\n");
	check(both.problems.empty() && both.settings.max_connections == 4, "settings: set together they agree");
	check(tcp::is_consistent(contradicting.settings) && tcp::is_consistent(problems.settings), "settings: what is read agrees");
	tcp::TcpSettings broken;
	broken.mss = 10;
	check(!tcp::is_consistent(broken), "settings: is_consistent sees a range");
}

} // namespace

int main()
{
	test_sequence();
	test_checksum();
	test_segments();
	test_timer();
	test_ring();
	test_settings();
	std::printf("tcp: %d checks, %d failed\n", checks, failed);
	return failed;
}
