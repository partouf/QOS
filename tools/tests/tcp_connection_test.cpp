// Host test of netstack's TCP state machine (Src/modules/netstack/
// tcp_connection): two connections through a simulated link that loses,
// duplicates, delays and reorders segments, every segment written as a
// real IPv4 packet and read back (checksums included). The time advances
// a millisecond per round (tools/tests/run.sh).
#include "ip/checksum.h"
#include "ip/ipv4.h"
#include "tcp/tcp_connection.h"
#include "tcp/tcp_segment.h"
#include "tcp/tcp_settings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace {

namespace tcp = netstack::tcp;
namespace ipv4 = netstack::ipv4;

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

// xorshift64: the same "random" network every run
class Random {
public:
	explicit Random(const std::uint64_t seed) : state_{seed} {}

	std::uint32_t below(const std::uint32_t limit)
	{
		state_ ^= state_ << 13;
		state_ ^= state_ >> 7;
		state_ ^= state_ << 17;
		return limit == 0 ? 0 : static_cast<std::uint32_t>(state_ % limit);
	}

private:
	std::uint64_t state_;
};

std::vector<std::byte> pattern(const std::size_t size, const std::uint32_t seed)
{
	std::vector<std::byte> bytes(size);
	std::uint32_t value = seed;
	for (auto &byte : bytes) {
		value = value * 1103515245 + 12345;
		byte = static_cast<std::byte>(value >> 16);
	}
	return bytes;
}

constexpr tcp::Endpoint A_ENDPOINT{{10, 0, 0, 1}, tcp::Port{40000}};
constexpr tcp::Endpoint B_ENDPOINT{{10, 0, 0, 2}, tcp::Port{80}};

// One side: its connection with its memory, an application that writes
// what it has and reads when it may, and what it saw
struct Peer {
	tcp::Endpoint endpoint;
	tcp::Connection connection;
	std::vector<std::byte> send_memory = std::vector<std::byte>(16384);
	std::vector<std::byte> receive_memory = std::vector<std::byte>(16384);
	tcp::TcpSettings settings;
	bool is_listening = false;	// a CLOSED peer takes a SYN (else it answers with a reset)
	std::vector<std::byte> to_send;
	std::size_t sent = 0;
	bool closes_when_sent = false;	// and everything expected was received
	std::size_t expected = 0;
	bool has_closed = false;
	bool reads = true;
	std::vector<std::byte> received;
	bool saw_end = false;		// read 0 after the peer's FIN
	tcp::Events events;
	std::vector<tcp::State> states;	// every state it went through, in order
	std::uint32_t data_segments_sent = 0;
	std::vector<std::uint32_t> data_sent_at;	// when each data segment went out
	std::uint32_t resets_sent = 0;
	std::uint32_t pure_acks_sent = 0;

	void note_state()
	{
		if (states.empty() || states.back() != connection.state()) {
			states.push_back(connection.state());
		}
	}
	bool went_through(const std::vector<tcp::State> &expected) const
	{
		std::size_t i = 0;
		for (const auto state : states) {
			if (i < expected.size() && state == expected[i]) {
				++i;
			}
		}
		return i == expected.size();
	}
};

class Simulation {
public:
	struct Packet {
		std::uint32_t arrives = 0;
		std::uint64_t order = 0;
		int to = 0;
		std::vector<std::byte> bytes;
	};

	Peer peers[2];
	std::uint32_t now = 1000;
	std::uint32_t loss_percent = 0;
	std::uint32_t duplicate_percent = 0;
	std::uint32_t delay = 5;
	std::uint32_t reorder_percent = 0;	// these are held back up to reorder_delay more
	std::uint32_t reorder_delay = 0;
	bool is_cut = false;	// the link drops everything
	int strips_scale_of = -1;	// this side's SYN goes without the window scale option: an older peer
	std::function<bool(int from, const tcp::Segment &)> drops;	// a targeted loss
	std::uint32_t lost = 0;
	std::uint32_t duplicated = 0;

	explicit Simulation(const std::uint64_t seed = 1) : random_{seed}
	{
		peers[0].endpoint = A_ENDPOINT;
		peers[1].endpoint = B_ENDPOINT;
	}

	Peer &a() { return peers[0]; }
	Peer &b() { return peers[1]; }

	void connect(const int from, const int to)
	{
		auto &peer = peers[from];
		peer.connection.connect(peer.settings, peer.endpoint, peers[to].endpoint, tcp::SequenceNumber{initial_of(from)},
			peer.send_memory, peer.receive_memory, now);
		peer.note_state();
	}

	// A crafted segment straight into a peer, as if it came from the other
	void inject(const int to, const tcp::Header &header, std::span<const std::byte> payload = {})
	{
		const auto bytes = packet_of(1 - to, header, payload);
		deliver(to, bytes);
	}

	// Rounds of one millisecond until done() or the time runs out; whether done
	bool run_until(const std::function<bool()> &done, const std::uint32_t limit_ms)
	{
		for (std::uint32_t round = 0; round < limit_ms; ++round) {
			if (done()) {
				return true;
			}
			step();
		}
		return done();
	}

	void step()
	{
		++now;
		for (std::size_t i = 0; i < wire_.size();) {
			if (static_cast<std::int32_t>(now - wire_[i].arrives) >= 0) {
				auto packet = std::move(wire_[i]);
				wire_.erase(wire_.begin() + static_cast<std::ptrdiff_t>(i));
				deliver(packet.to, packet.bytes);
			} else {
				++i;
			}
		}
		for (auto &peer : peers) {
			if (const auto deadline = peer.connection.deadline(now);
				deadline && static_cast<std::int32_t>(now - *deadline) >= 0) {
				peer.connection.on_time(now);
			}
			run_application(peer);
			peer.note_state();
		}
		for (int i = 0; i < 2; ++i) {
			flush(i);
		}
	}

	bool is_wire_empty() const { return wire_.empty(); }

private:
	static std::uint32_t initial_of(const int side) { return side == 0 ? 0xFFFFF000 : 0x7FFFFF00; }	// both wrap soon

	void run_application(Peer &peer)
	{
		auto &connection = peer.connection;
		if (peer.sent < peer.to_send.size()) {
			peer.sent += connection.send(std::span{peer.to_send}.subspan(peer.sent));
		}
		if (peer.closes_when_sent && !peer.has_closed && peer.sent == peer.to_send.size()
			&& peer.received.size() >= peer.expected && connection.state() != tcp::State::SYN_SENT && connection.state() != tcp::State::SYN_RECEIVED) {
			peer.has_closed = true;
			connection.close();
		}
		if (peer.reads) {
			std::byte buffer[1000];
			for (;;) {
				const auto count = connection.receive(buffer);
				if (count == 0) {
					break;
				}
				peer.received.insert(peer.received.end(), buffer, buffer + count);
			}
			if (connection.has_peer_closed() && connection.readable() == 0) {
				peer.saw_end = true;
			}
		}
		peer.events = peer.events | connection.take_events();
	}

	std::vector<std::byte> packet_of(const int from, const tcp::Header &header, const std::span<const std::byte> payload,
		const std::array<std::span<const std::byte>, 2> *pieces = nullptr)
	{
		const auto source = peers[from].endpoint.address;
		const auto destination = peers[1 - from].endpoint.address;
		const auto header_size = tcp::header_size(header);
		const std::size_t payload_size = pieces != nullptr ? (*pieces)[0].size() + (*pieces)[1].size() : payload.size();
		std::vector<std::byte> bytes(ipv4::HEADER_SIZE + header_size + payload_size);
		const auto segment = std::span{bytes}.subspan(ipv4::HEADER_SIZE);
		netstack::Checksum sum;
		auto at = segment.subspan(header_size);
		if (pieces != nullptr) {
			for (const auto piece : *pieces) {
				sum.add_copied(at.first(piece.size()), piece);
				at = at.subspan(piece.size());
			}
		} else {
			sum.add_copied(at, payload);
		}
		const bool written = tcp::write_header(segment, header, source, destination, sum)
			&& ipv4::write_header(bytes, {.source = source, .destination = destination, .protocol = ipv4::Protocol::TCP});
		check(written, "sim: segment written");
		return bytes;
	}

	void send(const int from, std::vector<std::byte> bytes)
	{
		if (is_cut) {
			++lost;
			return;
		}
		const auto packet = ipv4::read(bytes);
		const auto segment = tcp::read(*packet);
		if (drops && drops(from, *segment)) {
			++lost;
			return;
		}
		if (random_.below(100) < loss_percent) {
			++lost;
			return;
		}
		const int copies = random_.below(100) < duplicate_percent ? 2 : 1;
		duplicated += copies - 1;
		for (int i = 0; i < copies; ++i) {
			const auto held = random_.below(100) < reorder_percent ? 1 + random_.below(reorder_delay) : 0;
			wire_.push_back({.arrives = now + delay + held, .order = order_++, .to = 1 - from, .bytes = bytes});
		}
	}

	void flush(const int from)
	{
		auto &peer = peers[from];
		while (const auto out = peer.connection.next_segment(now)) {
			const auto pieces = peer.connection.send_ring().pieces(out->data_offset, out->data_length);
			auto header = out->header;
			if (strips_scale_of == from) {
				header.window_scale.reset();
			}
			auto bytes = packet_of(from, header, {}, &pieces);
			if (out->data_length > 0) {
				++peer.data_segments_sent;
				peer.data_sent_at.push_back(now);
			} else if (out->header.flags == tcp::Flags{tcp::Flag::ACK}) {
				++peer.pure_acks_sent;
			}
			if (out->header.flags.has(tcp::Flag::RST)) {
				++peer.resets_sent;
			}
			send(from, std::move(bytes));
		}
		peer.note_state();
	}

	void deliver(const int to, const std::vector<std::byte> &bytes)
	{
		const auto packet = ipv4::read(bytes);
		check(packet.has_value(), "sim: packet read back");
		const auto segment = tcp::read(*packet);
		check(segment.has_value(), "sim: segment read back (checksum right)");
		if (!packet || !segment) {
			return;
		}
		auto &peer = peers[to];
		auto &connection = peer.connection;
		if (connection.state() == tcp::State::CLOSED) {
			// what the table does: a listener takes a SYN, anything else gets a reset
			if (peer.is_listening && segment->header.flags == tcp::Flags{tcp::Flag::SYN}) {
				check(connection.accept(peer.settings, *segment, tcp::SequenceNumber{initial_of(to)}, peer.send_memory,
					peer.receive_memory, now), "sim: listener accepts the SYN");
				peer.note_state();
				return;
			}
			if (const auto reset = tcp::reset_for(*segment)) {
				++peer.resets_sent;
				send(to, packet_of(to, *reset, {}));
			}
			return;
		}
		connection.on_segment(*segment, now);
		peer.note_state();
	}

	Random random_;
	std::vector<Packet> wire_;
	std::uint64_t order_ = 0;
};

bool both_established(Simulation &sim)
{
	return sim.a().connection.state() == tcp::State::ESTABLISHED && sim.b().connection.state() == tcp::State::ESTABLISHED;
}

void test_handshake()
{
	Simulation sim;
	sim.b().is_listening = true;
	sim.connect(0, 1);
	check(sim.run_until([&] { return both_established(sim); }, 1000), "handshake: both ESTABLISHED");
	check(sim.a().events.has(tcp::Event::CONNECTED) && sim.b().events.has(tcp::Event::CONNECTED), "handshake: CONNECTED events");
	check(sim.a().went_through({tcp::State::SYN_SENT, tcp::State::ESTABLISHED})
		&& sim.b().went_through({tcp::State::SYN_RECEIVED, tcp::State::ESTABLISHED}), "handshake: the states");
	check(sim.a().connection.send_mss() == 1460 && sim.b().connection.send_mss() == 1460, "handshake: MSS 1460 both ways");
	check(sim.a().connection.congestion_window() == 4 * 1460, "handshake: initial window 4 segments");
	check(sim.a().connection.retransmission_timeout() == 200, "handshake: RTO from the SYN's round trip (10 ms: min_rto)");
	// a peer whose SYN names no MSS: default_peer_mss
	Simulation small;
	small.b().is_listening = true;
	small.b().settings.mss = 536;
	small.connect(0, 1);
	check(small.run_until([&] { return both_established(small); }, 1000) && small.a().connection.send_mss() == 536,
		"handshake: the smaller MSS");
}

void test_syn_lost()
{
	Simulation sim;
	sim.b().is_listening = true;
	bool dropped = false;
	sim.drops = [&](const int from, const tcp::Segment &segment) {
		if (from == 0 && segment.header.flags == tcp::Flags{tcp::Flag::SYN} && !dropped) {
			dropped = true;
			return true;
		}
		return false;
	};
	sim.connect(0, 1);
	const auto start = sim.now;
	check(sim.run_until([&] { return both_established(sim); }, 5000), "syn lost: established anyway");
	check(sim.now - start >= 1000 && sim.now - start < 1100, "syn lost: sent again after the initial RTO (1 s)");
	check(sim.a().connection.retransmission_timeout() == 3000, "syn lost: RTO 3 s once established (RFC 6298 5.7)");
	check(sim.a().connection.congestion_window() == 1460, "syn lost: initial window one segment");
	// SYN-ACK lost: the listener sends it again
	Simulation lost_reply;
	lost_reply.b().is_listening = true;
	bool reply_dropped = false;
	lost_reply.drops = [&](const int from, const tcp::Segment &segment) {
		if (from == 1 && segment.header.flags.has(tcp::Flag::SYN) && !reply_dropped) {
			reply_dropped = true;
			return true;
		}
		return false;
	};
	lost_reply.connect(0, 1);
	check(lost_reply.run_until([&] { return both_established(lost_reply); }, 5000), "syn-ack lost: established anyway");
}

void test_simultaneous_open()
{
	Simulation sim;
	sim.connect(0, 1);
	sim.connect(1, 0);
	check(sim.run_until([&] { return both_established(sim); }, 2000), "simultaneous open: both ESTABLISHED");
	check(sim.a().went_through({tcp::State::SYN_SENT, tcp::State::SYN_RECEIVED, tcp::State::ESTABLISHED})
		&& sim.b().went_through({tcp::State::SYN_SENT, tcp::State::SYN_RECEIVED, tcp::State::ESTABLISHED}),
		"simultaneous open: through SYN-RECEIVED");
	sim.a().to_send = pattern(5000, 1);
	sim.b().to_send = pattern(7000, 2);
	check(sim.run_until([&] { return sim.a().received.size() == 7000 && sim.b().received.size() == 5000; }, 5000)
		&& sim.a().received == sim.b().to_send && sim.b().received == sim.a().to_send, "simultaneous open: data both ways");
}

// A transfer both ways, then an orderly close by both; whether all arrived
bool transfer(Simulation &sim, const std::size_t a_to_b, const std::size_t b_to_a, const std::uint32_t limit_ms)
{
	sim.b().is_listening = true;
	sim.a().to_send = pattern(a_to_b, 11);
	sim.b().to_send = pattern(b_to_a, 22);
	sim.a().closes_when_sent = true;
	sim.b().closes_when_sent = true;
	sim.a().expected = b_to_a;
	sim.b().expected = a_to_b;
	sim.connect(0, 1);
	const bool done = sim.run_until([&] {
		return sim.a().connection.state() == tcp::State::CLOSED && sim.b().connection.state() == tcp::State::CLOSED;
	}, limit_ms);
	const bool ok = done && sim.b().received == sim.a().to_send && sim.a().received == sim.b().to_send;
	if (!ok) {
		std::printf("transfer: done %d, A: state %d ending %d received %zu sent %zu; B: state %d ending %d received %zu"
			" sent %zu\n", done, static_cast<int>(sim.a().connection.state()), static_cast<int>(sim.a().connection.ending()),
			sim.a().received.size(), sim.a().sent, static_cast<int>(sim.b().connection.state()),
			static_cast<int>(sim.b().connection.ending()), sim.b().received.size(), sim.b().sent);
	}
	return ok;
}

void test_transfers()
{
	Simulation clean;
	clean.a().settings.time_wait = 2000;
	clean.b().settings.time_wait = 2000;
	check(transfer(clean, 3 << 20, 1 << 20, 600000), "transfer: 3MB and 1MB, no loss, both closed");
	check(clean.a().connection.ending() == tcp::Ending::CLOSED && clean.b().connection.ending() == tcp::Ending::CLOSED,
		"transfer: ended in order");
	check(clean.a().saw_end && clean.b().saw_end, "transfer: both read to the end");
	check(clean.a().connection.statistics().retransmit_timeouts == 0 && clean.b().connection.statistics().retransmit_timeouts == 0,
		"transfer: no loss, no timeouts");
	std::printf("transfer clean: %u ms\n", clean.now - 1000);
	for (std::uint64_t seed = 1; seed <= 4; ++seed) {
		Simulation lossy{seed};
		lossy.loss_percent = 3;
		lossy.duplicate_percent = 2;
		lossy.reorder_percent = 5;
		lossy.reorder_delay = 15;
		lossy.a().settings.time_wait = 2000;
		lossy.b().settings.time_wait = 2000;
		const bool ok = transfer(lossy, 3 << 20, 2 << 20, 3600000);
		check(ok, "transfer: 3MB and 2MB through loss, duplicates and reordering, compared");
		const auto &a = lossy.a().connection.statistics();
		const auto &b = lossy.b().connection.statistics();
		std::printf("transfer lossy (seed %u): %s in %u ms, %u lost, %u duplicated; A: %u fast retransmits, %u timeouts,"
			" %u out of order; B: %u fast retransmits, %u timeouts, %u out of order\n", static_cast<unsigned>(seed),
			ok ? "ok" : "FAILED", lossy.now - 1000, lossy.lost, lossy.duplicated, a.fast_retransmits, a.retransmit_timeouts,
			a.out_of_order_dropped, b.fast_retransmits, b.retransmit_timeouts, b.out_of_order_dropped);
		check(a.fast_retransmits > 0, "transfer: loss recovered by fast retransmit too");
	}
}

void test_closing()
{
	// A closes first: FIN-WAIT-1, FIN-WAIT-2, TIME-WAIT; B CLOSE-WAIT, LAST-ACK
	{
		Simulation sim;
		sim.b().is_listening = true;
		sim.connect(0, 1);
		sim.run_until([&] { return both_established(sim); }, 1000);
		sim.a().connection.close();
		check(sim.run_until([&] { return sim.b().saw_end; }, 1000), "close: B reads the end");
		check(sim.run_until([&] { return sim.a().connection.state() == tcp::State::FIN_WAIT_2; }, 100),
			"close: A in FIN-WAIT-2");
		sim.b().connection.close();
		check(sim.run_until([&] { return sim.b().connection.state() == tcp::State::CLOSED; }, 1000), "close: B CLOSED");
		check(sim.a().connection.state() == tcp::State::TIME_WAIT && !sim.a().connection.holds_buffers(),
			"close: A in TIME-WAIT, no buffers");
		const auto entered = sim.now;
		check(sim.run_until([&] { return sim.a().connection.state() == tcp::State::CLOSED; }, 70000), "close: TIME-WAIT ends");
		check(sim.now - entered >= 59000 && sim.now - entered <= 60100, "close: TIME-WAIT lasted 2MSL (60 s)");
		check(sim.a().went_through({tcp::State::ESTABLISHED, tcp::State::FIN_WAIT_1, tcp::State::FIN_WAIT_2,
			tcp::State::TIME_WAIT, tcp::State::CLOSED}), "close: A's states");
		check(sim.b().went_through({tcp::State::ESTABLISHED, tcp::State::CLOSE_WAIT, tcp::State::LAST_ACK, tcp::State::CLOSED}),
			"close: B's states");
		check(sim.a().connection.ending() == tcp::Ending::CLOSED && sim.b().connection.ending() == tcp::Ending::CLOSED,
			"close: both ended in order");
	}
	// both at once: FIN-WAIT-1, CLOSING, TIME-WAIT on both sides
	{
		Simulation sim;
		sim.b().is_listening = true;
		sim.a().settings.time_wait = 1000;
		sim.b().settings.time_wait = 1000;
		sim.connect(0, 1);
		sim.run_until([&] { return both_established(sim); }, 1000);
		sim.a().connection.close();
		sim.b().connection.close();
		check(sim.run_until([&] {
			return sim.a().connection.state() == tcp::State::CLOSED && sim.b().connection.state() == tcp::State::CLOSED;
		}, 5000), "simultaneous close: both CLOSED");
		check(sim.a().went_through({tcp::State::FIN_WAIT_1, tcp::State::CLOSING, tcp::State::TIME_WAIT, tcp::State::CLOSED})
			&& sim.b().went_through({tcp::State::FIN_WAIT_1, tcp::State::CLOSING, tcp::State::TIME_WAIT, tcp::State::CLOSED}),
			"simultaneous close: through CLOSING and TIME-WAIT");
	}
	// a FIN-WAIT-2 whose peer never closes: given up after time_wait
	{
		Simulation sim;
		sim.b().is_listening = true;
		sim.connect(0, 1);
		sim.run_until([&] { return both_established(sim); }, 1000);
		sim.a().connection.close();
		sim.run_until([&] { return sim.a().connection.state() == tcp::State::FIN_WAIT_2; }, 1000);
		check(sim.run_until([&] { return sim.a().connection.state() == tcp::State::CLOSED; }, 61000),
			"fin-wait-2: closed after time_wait without the peer's FIN");
	}
	// the last ACK lost: B sends its FIN again, A (TIME-WAIT) answers
	{
		Simulation sim;
		sim.b().is_listening = true;
		sim.a().settings.time_wait = 5000;
		sim.connect(0, 1);
		sim.run_until([&] { return both_established(sim); }, 1000);
		sim.a().connection.close();
		sim.run_until([&] { return sim.b().saw_end; }, 1000);
		bool dropped = false;
		sim.drops = [&](const int from, const tcp::Segment &) {
			if (from == 0 && sim.a().connection.state() == tcp::State::TIME_WAIT && !dropped) {
				dropped = true;
				return true;
			}
			return false;
		};
		sim.b().connection.close();
		check(sim.run_until([&] { return sim.b().connection.state() == tcp::State::CLOSED; }, 3000) && dropped,
			"last ack lost: B's FIN again, answered from TIME-WAIT");
	}
}

void test_resets()
{
	const auto established = [](Simulation &sim) {
		sim.b().is_listening = true;
		sim.connect(0, 1);
		sim.run_until([&] { return both_established(sim); }, 1000);
	};
	{
		Simulation sim;
		established(sim);
		sim.a().connection.abort();
		check(sim.a().connection.ending() == tcp::Ending::ABORTED, "abort: ABORTED");
		check(sim.run_until([&] { return sim.b().connection.state() == tcp::State::CLOSED; }, 100)
			&& sim.b().connection.ending() == tcp::Ending::RESET, "abort: the peer reset");
	}
	{
		Simulation sim;
		established(sim);
		sim.b().reads = false;
		sim.a().to_send = pattern(100, 3);
		sim.run_until([&] { return sim.b().connection.readable() == 100; }, 1000);
		sim.b().connection.close();
		check(sim.b().connection.ending() == tcp::Ending::ABORTED, "close with unread data: a reset instead (RFC 2525)");
		check(sim.run_until([&] { return sim.a().connection.state() == tcp::State::CLOSED; }, 100)
			&& sim.a().connection.ending() == tcp::Ending::RESET, "close with unread data: the peer reset");
	}
	{
		Simulation sim;
		established(sim);
		sim.a().connection.close();
		sim.run_until([&] { return sim.a().connection.state() == tcp::State::FIN_WAIT_2; }, 1000);
		sim.b().to_send = pattern(10, 4);
		check(sim.run_until([&] { return sim.b().connection.state() == tcp::State::CLOSED; }, 1000)
			&& sim.b().connection.ending() == tcp::Ending::RESET && sim.a().connection.ending() == tcp::Ending::ABORTED,
			"data after close: reset");
	}
	{
		Simulation sim;
		established(sim);
		const auto acks_before = sim.b().pure_acks_sent;
		auto &b = sim.b().connection;
		// what B expects next is A's SND.NXT: 0xFFFFF001; a reset 100 further on is in the window, not exact
		sim.inject(1, {.source_port = A_ENDPOINT.port, .destination_port = B_ENDPOINT.port,
			.sequence = tcp::SequenceNumber{0xFFFFF001 + 100}, .flags = tcp::Flag::RST});
		check(b.state() == tcp::State::ESTABLISHED && b.statistics().challenge_acks == 1, "reset in the window: challenge ACK");
		sim.step();
		check(sim.b().pure_acks_sent == acks_before + 1, "reset in the window: the ACK went out");
		sim.inject(1, {.source_port = A_ENDPOINT.port, .destination_port = B_ENDPOINT.port,
			.sequence = tcp::SequenceNumber{0x12345678}, .flags = tcp::Flag::RST});
		check(b.state() == tcp::State::ESTABLISHED && b.statistics().challenge_acks == 1, "reset outside the window: ignored");
		sim.inject(1, {.source_port = A_ENDPOINT.port, .destination_port = B_ENDPOINT.port,
			.sequence = tcp::SequenceNumber{0xFFFFF001}, .flags = tcp::Flag::SYN});
		check(b.state() == tcp::State::ESTABLISHED && b.statistics().challenge_acks == 2, "SYN when synchronized: challenge ACK");
		sim.run_until([] { return false; }, 50);
		check(sim.a().connection.state() == tcp::State::ESTABLISHED, "challenge ACKs: A unharmed");
		sim.inject(1, {.source_port = A_ENDPOINT.port, .destination_port = B_ENDPOINT.port,
			.sequence = tcp::SequenceNumber{0xFFFFF001}, .flags = tcp::Flag::RST});
		check(b.state() == tcp::State::CLOSED && b.ending() == tcp::Ending::RESET, "reset exactly at RCV.NXT: closed");
	}
	{
		Simulation sim;
		sim.connect(0, 1);	// B is no listener
		check(sim.run_until([&] { return sim.a().connection.state() == tcp::State::CLOSED; }, 1000)
			&& sim.a().connection.ending() == tcp::Ending::REFUSED, "connect to a closed port: REFUSED");
	}
	{
		const tcp::Segment reset{.source = A_ENDPOINT, .destination = B_ENDPOINT,
			.header = {.sequence = tcp::SequenceNumber{5}, .flags = tcp::Flag::RST}};
		check(!tcp::reset_for(reset).has_value(), "never a reset for a reset");
		const tcp::Segment with_ack{.source = A_ENDPOINT, .destination = B_ENDPOINT,
			.header = {.sequence = tcp::SequenceNumber{5}, .acknowledgement = tcp::SequenceNumber{77}, .flags = tcp::Flag::ACK}};
		const auto answer = tcp::reset_for(with_ack);
		check(answer && answer->sequence == tcp::SequenceNumber{77} && answer->flags == tcp::Flags{tcp::Flag::RST}
			&& answer->source_port == B_ENDPOINT.port, "reset for an ACK: its acknowledgement as the sequence");
		const tcp::Segment syn{.source = A_ENDPOINT, .destination = B_ENDPOINT,
			.header = {.sequence = tcp::SequenceNumber{5}, .flags = tcp::Flag::SYN}};
		const auto syn_answer = tcp::reset_for(syn);
		check(syn_answer && syn_answer->acknowledgement == tcp::SequenceNumber{6}
			&& syn_answer->flags == (tcp::Flags{tcp::Flag::RST} | tcp::Flag::ACK), "reset for a SYN: acknowledges it");
	}
}

void test_zero_window()
{
	Simulation sim;
	sim.b().is_listening = true;
	sim.b().reads = false;
	sim.a().to_send = pattern(100000, 5);
	sim.connect(0, 1);
	sim.run_until([&] { return sim.b().connection.readable() == 16384; }, 5000);
	check(sim.b().connection.readable() == 16384, "zero window: the reader's ring fills");
	sim.run_until([] { return false; }, 3000);
	check(sim.a().connection.statistics().zero_window_probes >= 2, "zero window: probes with back-off");
	check(sim.a().connection.statistics().retransmit_timeouts == 0, "zero window: probes, not retransmissions");
	check(sim.a().connection.state() == tcp::State::ESTABLISHED && sim.b().connection.readable() == 16384,
		"zero window: nothing more taken");
	const auto segments_before = sim.a().data_segments_sent;
	sim.b().reads = true;
	const auto opened = sim.now;
	check(sim.run_until([&] { return sim.a().data_segments_sent > segments_before; }, 2000)
		&& sim.now - opened < 30, "zero window: a window update, not the next probe, starts the sender");
	check(sim.run_until([&] { return sim.b().received.size() == 100000; }, 20000) && sim.b().received == sim.a().to_send,
		"zero window: everything arrives once reading again");
	// the reader's side of probes: a byte past a zero window is answered, not taken
	Simulation probe;
	probe.b().is_listening = true;
	probe.b().reads = false;
	probe.a().to_send = pattern(16384, 6);
	probe.connect(0, 1);
	probe.run_until([&] { return probe.b().connection.readable() == 16384; }, 5000);
	probe.run_until([&] { return probe.is_wire_empty(); }, 100);
	const auto acks_before = probe.b().pure_acks_sent;
	const std::byte extra[1]{std::byte{0x42}};
	probe.inject(1, {.source_port = A_ENDPOINT.port, .destination_port = B_ENDPOINT.port,
		.sequence = tcp::SequenceNumber{0xFFFFF001 + 16384}, .acknowledgement = tcp::SequenceNumber{0x7FFFFF01},
		.flags = tcp::Flag::ACK, .window = 16384}, extra);
	probe.step();
	check(probe.b().connection.readable() == 16384 && probe.b().pure_acks_sent == acks_before + 1,
		"zero window: a one-byte probe answered with an ACK, not taken");
}

void test_giving_up()
{
	{
		Simulation sim;
		sim.b().is_listening = true;
		sim.connect(0, 1);
		sim.run_until([&] { return both_established(sim); }, 1000);
		sim.is_cut = true;
		sim.a().to_send = pattern(3000, 7);
		const auto start = sim.now;
		check(sim.run_until([&] { return sim.a().connection.state() == tcp::State::CLOSED; }, 200000)
			&& sim.a().connection.ending() == tcp::Ending::TIMED_OUT, "giving up: TIMED_OUT");
		const auto &times = sim.a().data_sent_at;
		bool doubling = times.size() >= 6;
		for (std::size_t i = 3; i + 1 < times.size() && doubling; ++i) {
			const auto before = times[i] - times[i - 1];
			const auto after = times[i + 1] - times[i];
			doubling = after >= 2 * before - 2 || after >= 60000 - 2;
		}
		check(doubling, "giving up: retransmissions back off (doubling, up to max_rto)");
		check(sim.now - start >= 100000 && sim.now - start < 102000,
			"giving up: after retransmit_timeout (100 s) from the first retransmission");
		check(sim.a().events.has(tcp::Event::ASK_NEIGHBOUR), "giving up: the next hop's MAC asked for again (R1)");
		std::printf("giving up: %zu data segments sent, the last after %u ms\n", times.size(),
			times.empty() ? 0 : times.back() - start);
	}
	{
		Simulation sim;
		sim.is_cut = true;
		sim.connect(0, 1);
		const auto start = sim.now;
		check(sim.run_until([&] { return sim.a().connection.state() == tcp::State::CLOSED; }, 100000)
			&& sim.a().connection.ending() == tcp::Ending::TIMED_OUT, "connect into nothing: TIMED_OUT");
		check(sim.a().connection.statistics().segments_sent == 6, "connect into nothing: the SYN and syn_retries (5) again");
		check(sim.now - start <= 75000, "connect into nothing: within connect_timeout");
		std::printf("connect into nothing: gave up after %u ms\n", sim.now - start);
	}
	{
		Simulation sim;
		sim.b().is_listening = true;
		sim.b().settings.handshake_timeout = 5000;
		sim.drops = [](const int from, const tcp::Segment &segment) {
			return from == 0 && !segment.header.flags.has(tcp::Flag::SYN);	// A's ACK never comes
		};
		sim.connect(0, 1);
		check(sim.run_until([&] {
			return sim.b().connection.state() == tcp::State::CLOSED && sim.b().states.size() > 1;
		}, 10000) && sim.b().connection.ending() == tcp::Ending::TIMED_OUT, "half open: dropped after handshake_timeout");
		check(sim.b().resets_sent == 0, "half open: dropped silently");
	}
}

void test_fast_retransmit()
{
	Simulation sim;
	sim.b().is_listening = true;
	sim.a().to_send = pattern(200000, 8);
	sim.connect(0, 1);
	check(sim.run_until([&] { return sim.b().received.size() == 200000; }, 20000), "fast retransmit: warm up");
	sim.run_until([&] { return sim.is_wire_empty(); }, 100);
	const auto timeouts_before = sim.a().connection.statistics().retransmit_timeouts;
	// a burst of ten full segments; the third is lost once
	const std::size_t burst = 10 * 1460;
	const auto more = pattern(burst, 9);
	const auto third = tcp::SequenceNumber{0xFFFFF001 + 200000 + 2 * 1460};
	bool dropped = false;
	sim.drops = [&](const int from, const tcp::Segment &segment) {
		if (from == 0 && segment.header.sequence == third && !segment.payload.empty() && !dropped) {
			dropped = true;
			return true;
		}
		return false;
	};
	sim.a().to_send.insert(sim.a().to_send.end(), more.begin(), more.end());
	const auto start = sim.now;
	check(sim.run_until([&] { return sim.b().received.size() == 200000 + burst; }, 5000), "fast retransmit: all arrived");
	check(dropped, "fast retransmit: the third was lost");
	check(sim.a().connection.statistics().fast_retransmits == 1, "fast retransmit: one fast retransmit");
	check(sim.a().connection.statistics().retransmit_timeouts == timeouts_before, "fast retransmit: not by the timer");
	check(sim.now - start < 100, "fast retransmit: recovered within a few round trips");
	const auto &statistics = sim.a().connection.statistics();
	std::printf("fast retransmit: %u ms, %u fast retransmits, %u timeouts (%u before), %u duplicate ACKs\n", sim.now - start,
		statistics.fast_retransmits, statistics.retransmit_timeouts, timeouts_before, statistics.duplicate_acks_received);
	check(sim.b().received == sim.a().to_send, "fast retransmit: the data right");
}

// 1MB receive rings: the window scaled, gaps kept
void large_rings(Simulation &sim)
{
	for (auto *peer : {&sim.a(), &sim.b()}) {
		peer->receive_memory.resize(1 << 20);
		peer->send_memory.resize(1 << 20);
		peer->settings.time_wait = 2000;
	}
}

void test_large_windows()
{
	Simulation clean;
	large_rings(clean);
	std::uint32_t most = 0;	// the most that was on its way at once
	struct {
		tcp::SequenceNumber sent;
		bool has_sent = false;
	} highest;
	clean.drops = [&](const int from, const tcp::Segment &segment) {
		if (from == 0 && !segment.payload.empty()) {
			highest.sent = segment.header.sequence + static_cast<std::uint32_t>(segment.payload.size());
			highest.has_sent = true;
		} else if (from == 1 && highest.has_sent && segment.header.acknowledgement < highest.sent) {
			most = std::max(most, highest.sent - segment.header.acknowledgement);
		}
		return false;
	};
	check(transfer(clean, 8 << 20, 1 << 20, 600000), "large windows: 8MB and 1MB, no loss");
	check(most > 200000 && most <= (1 << 20), "large windows: more than 64KB on its way");
	std::printf("large windows: %u ms, at most %u bytes on their way\n", clean.now - 1000, most);

	for (int side = 0; side < 2; ++side) {
		Simulation old;
		large_rings(old);
		old.strips_scale_of = side;
		bool is_offered = false;
		old.drops = [&](const int from, const tcp::Segment &segment) {
			is_offered = is_offered || (side == 0 && from == 1 && segment.header.window_scale);
			return false;
		};
		check(transfer(old, 2 << 20, 2 << 20, 600000), "large windows: a peer without scaling");
		check(!is_offered, "large windows: not offered in answer to a SYN without it");
	}

	for (std::uint64_t seed = 1; seed <= 20; ++seed) {
		Simulation lossy{seed};
		large_rings(lossy);
		lossy.loss_percent = 2;
		lossy.duplicate_percent = 2;
		lossy.reorder_percent = 10;
		lossy.reorder_delay = 15;
		check(transfer(lossy, 4 << 20, 3 << 20, 3600000), "large windows: 4MB and 3MB through loss and reordering, compared");
		const auto &b = lossy.b().connection.statistics();
		check(b.out_of_order_kept > 0, "large windows: pieces after gaps kept");
		std::printf("large windows lossy (seed %u): %u ms, kept %u, dropped %u\n", static_cast<unsigned>(seed), lossy.now - 1000,
			b.out_of_order_kept, b.out_of_order_dropped);
	}
}

// Segments 2, 4 and 3 (with the FIN) before 1: one ACK for all once 1 is there
void test_gaps()
{
	Simulation sim;
	sim.b().is_listening = true;
	sim.b().reads = false;
	sim.connect(0, 1);
	check(sim.run_until([&] { return both_established(sim); }, 1000), "gaps: connected");
	const auto data = pattern(400, 7);
	const tcp::SequenceNumber start{0xFFFFF001};	// A's first byte
	const auto give = [&](const std::uint32_t piece, const bool has_fin) {
		sim.inject(1, {.source_port = A_ENDPOINT.port, .destination_port = B_ENDPOINT.port, .sequence = start + piece * 100,
			.acknowledgement = tcp::SequenceNumber{0x7FFFFF01}, .flags = has_fin ? tcp::Flags{tcp::Flag::ACK} | tcp::Flag::FIN : tcp::Flags{tcp::Flag::ACK},
			.window = 16384}, std::span{data}.subspan(piece * 100, 100));
	};
	auto &b = sim.b().connection;
	give(1, false);
	give(3, true);
	give(1, false);
	give(2, false);
	check(b.readable() == 0 && !b.has_peer_closed(), "gaps: nothing to read before the first piece");
	give(0, false);
	check(b.readable() == 400 && b.has_peer_closed(), "gaps: all of it, and the FIN, once it is there");
	std::vector<std::byte> read(400);
	check(b.receive(read) == 400 && read == data, "gaps: the bytes right");
}

} // namespace

int main()
{
	test_handshake();
	test_syn_lost();
	test_simultaneous_open();
	test_closing();
	test_resets();
	test_zero_window();
	test_giving_up();
	test_fast_retransmit();
	test_transfers();
	test_large_windows();
	test_gaps();
	std::printf("tcp_connection: %d checks, %d failed\n", checks, failed);
	return failed;
}
