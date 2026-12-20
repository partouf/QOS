#pragma once

// TCP's connections and listeners, the glue between the state machine
// (tcp_connection.h) and the stack (Docs/Tcp.md, "Glue"):
//
// - Slots, made in blocks as connections need them, up to max_connections
//   of etc/tcp.conf (by default 65536: as many as there are ports; never
//   freed): a connection's number holds its slot and a generation, so the
//   number of a closed connection never reaches the next one. A slot's two
//   rings (send_buffer + receive_buffer bytes, kernel heap) are taken when
//   it is used and given back on TIME-WAIT or CLOSED.
// - Locks: the table lock (slots' four-tuples and use, listeners and their
//   queues, the reset queue, the earliest deadline), held only to search and
//   change those; a lock per slot (its connection, rings, MAC). The table
//   lock is never held while taking a slot's lock; a slot's lock may be
//   held while taking the table lock (moving a finished handshake into its
//   listener's queue, freeing the slot). No lock is held while sending.
// - Receiving never sends: receive() changes state, marks the slot as
//   having output, and queues a reset for a segment nobody takes; flush()
//   (polling::step, after the devices are drained) builds each segment
//   under the slot's lock, copying the payload from the send ring into a
//   frame on the stack with its checksum in the same pass, releases the
//   lock, then hands the frame to the link. Only one processor at a time
//   flushes a slot (a lock taken with try_lock: another one leaves it to
//   the holder), so its segments leave in the order they were built. TCP
//   never waits for ARP: a
//   connection keeps its next hop's MAC; without it the segment is dropped,
//   an ARP request goes out, and the retransmission timer tries again.
// - A new connection takes a free slot, else a new block's, and only at
//   max_connections the oldest TIME-WAIT slot; a SYN finding none of those
//   else it is answered with a reset; a SYN for a listener whose backlog
//   (finished and half-open handshakes) is full is dropped silently.
// - Owners: each connection and listener keeps the program that made it;
//   abort_owned_by resets an ended program's connections and closes its
//   listeners.
// - Timers: the earliest deadline of all slots; run_timers walks the slots
//   only when it is due.

#include "link/interface.h"
#include "ip/ipv4.h"
#include "calls/port_allocator.h"
#include "tcp/tcp_connection.h"
#include "tcp/tcp_segment.h"
#include "tcp/tcp_settings.h"
#include "qos/modules/netstack.h"
#include "qos/net/network_device.h"
#include "qos/spinlock.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace netstack {

class TcpTable {
public:
	static constexpr std::uint32_t MAX_LISTENERS = 16;
	static constexpr std::uint32_t MAX_BACKLOG = 64;	// default_backlog's limit
	static constexpr std::uint32_t MAX_PENDING_RESETS = 16;

	// Make the slots; once, before anything else
	void start(const tcp::TcpSettings &settings, std::uint64_t secret);
	[[nodiscard]] const tcp::TcpSettings &settings() const { return settings_; }

	struct ListenRequest {
		std::optional<ipv4::Address> address;	// nothing: every address
		tcp::Port port;
		std::uint32_t backlog = 0;		// 0: the default
		std::uint32_t send_buffer = 0;		// 0: the default
		std::uint32_t receive_buffer = 0;
		std::uint32_t owner = 0;
	};
	[[nodiscard]] std::expected<Listener, TcpError> listen(const ListenRequest &request);
	bool unlisten(Listener listener, std::uint32_t now);

	// The oldest finished handshake, out of the listener's queue: nothing
	// if none is waiting
	[[nodiscard]] std::expected<std::optional<ConnectionInfo>, TcpError> accept(Listener listener);
	// Whether accept() would give something now: a connection, or that the
	// listener is gone (taking nothing)
	[[nodiscard]] bool can_accept(Listener listener);

	// Where a connection's segments go, found before (outside every lock)
	struct Path {
		Interface *interface = nullptr;
		ipv4::Address source;
		ipv4::Address next_hop;
		qos::net::MacAddress mac{};
	};

	struct ConnectRequest {
		Path path;
		tcp::Endpoint remote;
		tcp::Port local_port;			// 0: a free one
		std::uint32_t send_buffer = 0;		// 0: the default
		std::uint32_t receive_buffer = 0;
		std::uint32_t timeout = 0;		// 0: connect_timeout
		std::uint32_t owner = 0;
	};
	// A new connection in SYN-SENT (its SYN goes out at the next flush)
	[[nodiscard]] std::expected<ConnectionInfo, TcpError> connect(const ConnectRequest &request, std::uint32_t now);

	struct Status {
		tcp::State state = tcp::State::CLOSED;
		tcp::Ending ending = tcp::Ending::NONE;
		std::uint32_t readable = 0;
		std::uint32_t writable = 0;
		bool has_peer_closed = false;
		TcpError error = TcpError::NO_CONNECTION;	// why, once CLOSED
	};
	[[nodiscard]] std::optional<Status> status(Connection connection);

	// Into the send ring (how much it took) and out of the receive ring (how
	// much was read); NO_CONNECTION if it isn't one
	[[nodiscard]] std::expected<std::uint32_t, TcpError> send(Connection connection, std::span<const std::byte> data,
		std::uint32_t now);
	[[nodiscard]] std::expected<std::uint32_t, TcpError> receive(Connection connection, std::span<std::byte> out,
		std::uint32_t now);
	bool close(Connection connection, std::uint32_t now);
	bool abort(Connection connection, std::uint32_t now);

	// The stack's side: a segment that arrived on interface for one of its
	// addresses (never sends), what is due to go out, the timers
	void receive(Interface &interface, const tcp::Segment &segment, std::uint32_t now);
	void flush(std::uint32_t now);
	void run_timers(std::uint32_t now);
	void abort_owned_by(std::uint32_t owner, std::uint32_t now);

private:
	enum class Use : std::uint8_t {
		FREE,
		OPENING,	// taken, its connection not made yet
		LIVE,
	};

	struct Slot {
		qos::SpinLock lock;
		// the table lock's (changed under both locks)
		Use use = Use::FREE;
		std::uint32_t generation = 0;
		tcp::Endpoint local;
		tcp::Endpoint remote;
		bool is_time_wait = false;
		std::uint32_t time_wait_since = 0;
		std::optional<std::uint32_t> deadline;
		std::uint32_t listener = NO_LISTENER;	// a passive connection's until accepted (its index)
		std::uint32_t listener_generation = 0;
		bool is_queued = false;			// in its listener's queue
		// the slot lock's
		tcp::Connection connection;
		Path path;
		bool has_mac = false;
		std::byte *memory = nullptr;	// the send ring and the first receive ring
		std::byte *grown_receive = nullptr;	// the receive ring once it grew (grow_receive)
		std::uint32_t owner = 0;
		bool is_held = false;			// an application has its number
		bool must_ask_neighbour = false;
		std::atomic<bool> has_output{false};
		qos::SpinLock flush_lock;		// one processor sends its segments, in order (try_lock only)
	};

	struct ListenerEntry {
		bool is_used = false;
		std::uint32_t generation = 0;
		std::optional<ipv4::Address> address;
		tcp::Port port;
		std::uint32_t backlog = 0;
		std::uint32_t send_buffer = 0;
		std::uint32_t receive_buffer = 0;
		std::uint32_t owner = 0;
		std::uint32_t half_open = 0;
		std::array<Connection, MAX_BACKLOG> queue{};
		std::uint32_t queue_start = 0;
		std::uint32_t queue_count = 0;
	};

	struct PendingReset {
		Interface *interface = nullptr;
		ipv4::Address source;
		ipv4::Address destination;
		tcp::Header header;
	};

	static constexpr std::uint32_t NO_LISTENER = 0xFFFFFFFF;

	// Under the table lock
	[[nodiscard]] std::optional<std::uint32_t> find_slot_held(const tcp::Endpoint &local, const tcp::Endpoint &remote) const;
	[[nodiscard]] std::optional<std::uint32_t> find_listener_held(ipv4::Address address, tcp::Port port) const;
	[[nodiscard]] std::optional<std::uint32_t> take_slot_held(const tcp::Endpoint &local, const tcp::Endpoint &remote);
	[[nodiscard]] bool is_port_taken_held(std::optional<ipv4::Address> address, tcp::Port port) const;
	[[nodiscard]] ListenerEntry *listener_of_held(Listener listener);
	void queue_reset_held(Interface &interface, const tcp::Segment &segment);
	void note_deadline_held(std::optional<std::uint32_t> deadline, std::uint32_t now);

	[[nodiscard]] bool is_current_held(std::uint32_t index, std::uint32_t generation) const;

	// Run action(slot, index) under the slot's lock if connection is still
	// its connection; its result (false if not)
	template <typename Action>
	bool with_slot(Connection connection, const Action &action);

	// Under the slot's lock
	void after_change(std::uint32_t index, std::uint32_t now);
	void release_memory(Slot &slot);
	// The slot's receive ring twice as large, if its connection wants that
	// (data comes faster than its program reads); kept as it is without memory
	void grow_receive(Slot &slot);
	// A new connection's first receive ring: at most FIRST_RECEIVE_RING, it
	// grows towards the receive_buffer asked for as it fills
	static constexpr std::uint32_t FIRST_RECEIVE_RING = 65536;

	void open_passive(Interface &interface, const tcp::Segment &syn, std::uint32_t listener, std::uint32_t now);
	bool flush_slot(std::uint32_t index, std::uint32_t now);
	void flush_resets();
	[[nodiscard]] tcp::SequenceNumber initial_sequence(const tcp::Endpoint &local, const tcp::Endpoint &remote,
		std::uint32_t now) const;
	[[nodiscard]] std::uint32_t buffer_size(std::uint32_t requested, std::uint32_t standard) const;
	[[nodiscard]] Connection handle_of(std::uint32_t index) const;

	tcp::TcpSettings settings_;
	std::uint64_t secret_ = 0;
	// The slots, made a block at a time as connections need them (never
	// moved or freed: a slot's lock and references stay good), up to
	// settings_.max_connections (all ports by default). slot_count_ is
	// published after its block, so a loop over the slots without the
	// table lock sees only made ones.
	static constexpr std::uint32_t SLOT_BLOCK = 64;
	static constexpr std::uint32_t MAX_SLOTS = 65536;	// a connection's number holds the slot in 16 bits
	Slot *blocks_[MAX_SLOTS / SLOT_BLOCK] = {};
	std::atomic<std::uint32_t> slot_count_{0};

	Slot &slot_at(const std::uint32_t index) const { return blocks_[index / SLOT_BLOCK][index % SLOT_BLOCK]; }
	// the slots that may be used: made, and below max_connections
	[[nodiscard]] std::uint32_t slots_made() const
	{
		const auto made = slot_count_.load(std::memory_order_acquire);
		return made < settings_.max_connections ? made : settings_.max_connections;
	}
	// One more block of free slots (the table lock held); false at the limit or without memory
	bool grow_held();
	ListenerEntry listeners_[MAX_LISTENERS]{};
	std::array<PendingReset, MAX_PENDING_RESETS> resets_{};
	std::uint32_t reset_count_ = 0;
	std::optional<std::uint32_t> earliest_deadline_;
	qos::SpinLock lock_;
};

} // namespace netstack
