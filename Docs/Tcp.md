# TCP: the design

TCP for QOS's network stack, so that programs get reliable byte streams and
`netterm` can serve a terminal to a telnet client. It was written as a plan
and is now built as planned, with the changes listed in "Status and what
changed while building it" at the end. It follows the way `netstack` is
built (`Modules.md`): pure protocol code that is tested on the host, and
thin glue that ties it to interfaces, devices and sockets. An independent
review checked the plan against the code; its findings are worked in below
(the receive path, polling, acknowledgements, slots, the telnet layer).

## Goals and limits

- **Correct first:** RFC 9293 (TCP, consolidated), with the parts that make
  a connection survive a real network: the three-way handshake, ordered
  byte streams, acknowledgements, retransmission with RFC 6298's timer,
  flow control (the receive window, opening again on its own), congestion
  control (RFC 5681: slow start, congestion avoidance, fast retransmit),
  closing in both directions, resets.
- **Both directions:** listening and accepting (a telnet server), and
  connecting (a program talking to a server).
- **Efficient where it counts:** no heap allocation per segment, one copy
  into a connection's buffers and one out, the checksum in one pass,
  in-order acknowledgements combined, timers checked only when one is due.
- **Checksums in software:** every network driver keeps checksum offloading
  off (`qos/net/network_device.h`): `netstack` computes and checks every
  IP/UDP/TCP checksum itself. Using the cards' offloading needs a plan of
  its own (the device saying what it can do, the stack leaving those
  checksums to it, the host tests still covering the software path).
- **Left out:** SACK and timestamps, urgent data (acknowledged, ignored), IPv6,
  keep-alive, NewReno's partial-ACK recovery (RFC 6582: several losses in
  one window fall back to the retransmission timer). Window scaling and
  keeping out-of-order segments came on 2026-12-16 ("Large windows").

## The design in one picture

```
 netterm (UDP and telnet in one loop)   programs (data/test/tcptest)
                \                           /
      netsockets: Listener, Stream (typed handles, owned by programs)
                              |
 netstack:  step(): poll each interface (one drainer at a time), flush TCP
            output, timers          ← every waiting loop calls it
            tcp_table   connection slots (generation handles), listeners,
                        TCP port space, an RST queue, owners
            ├── tcp_connection   the state machine: segments, data and time
            │                    in, segments to send and events out (no I/O)
            ├── tcp_segment      reading and writing headers (pure)
            ├── tcp_sequence     sequence-number arithmetic (pure)
            ├── tcp_timer        RFC 6298 RTO estimator (pure)
            └── byte_ring        fixed-size byte buffers (pure)
            deliver → tcp_table.receive (never sends)
            transmit ← step()'s flush (never waits for ARP)
```

The centre is **`tcp_connection`, a state machine without I/O**: it is given
segments, data from the application and the current time, and it says what
to send and what happened. It never touches a device, a lock or a clock.
That makes it testable on the host against itself, through a simulated
network that loses, duplicates and reorders segments.

## Receiving, sending and polling (the rules)

**Since 2026-12-19** (below, "Waiting and interrupts"): the boot processor steps the stack in its background work, at once after a card's interrupt (MSI) and at every tick, and a waiting loop waits to be woken instead of polling. Before that: the stack has no threads and no network interrupts: whoever waits, polls. Between two steps that found nothing a waiting loop rests (`polling::rest()`: `uptime::nap`, 200 µs while there is traffic, up to 5 ms after a second without, halted rather than spinning), so a frame is seen up to that much later; that is still how a wait goes while a card has no interrupt.
TCP adds sending in reply to receiving, which the current code can't take
as it is: `link::send_ipv4` waits for ARP by polling the card itself, so a
reply sent from the receive path would poll inside polling, taking a
connection's lock twice (`qos::SpinLock` isn't re-entrant: a hang) and
stacking 3KB of frames per level on a 16KB kernel stack. And several
waiters poll the same card on several processors at once (the boot's
`nettermd` always does), so frames are delivered out of order. The rules:

1. **Receiving never sends.** `deliver` and `tcp_table.receive` change state
   only: a connection is marked "has output" (an ACK, data, a FIN), an RST
   goes into a small queue of the table.
2. **One function does the work: `netstack::step()`.** Poll every interface
   until it is empty, then run the timers that are due, then flush every
   connection's output and the RST queue (timers before the flush, so a
   retransmission goes out in the same step). Every waiting loop calls it: `receiving`,
   the TCP exports, `netterm`, first in every round, before it looks for
   data or room and before it checks the timeout: a call with a timeout of 0
   (libposix's `poll` and `select`, `O_NONBLOCK`) must still do the work, or
   a program that only polls never sees what the card holds (curl stalled
   until another program's call drained it). `wait_for_neighbour` (UDP's
   ARP wait) polls but never flushes.
3. **One drainer per interface.** Each interface gets a poll lock taken with
   `try_lock`: its holder reads and delivers until the card is empty;
   other waiters don't wait for it, they check their own condition and go
   on. Frames are thus delivered in the order the card received them, so
   dropping out-of-order segments only costs something when the network
   itself loses or reorders. The holder never waits for ARP.
4. **TCP never waits for ARP.** A connection resolves its next hop's MAC when
   it is made (`connect`, or the SYN that reaches a listener), outside every
   lock, and keeps it. The neighbour table also learns the sender's MAC from
   every IPv4 frame for this host, not only from ARP. On a miss while
   flushing: an ARP request goes out, the segment is dropped, the
   retransmission timer sends it again.
5. **Segments are built under the connection's lock, sent without it.** The
   flush copies the payload from the send ring into a frame on the stack
   under the connection's lock, releases it, then hands the frame to the
   link. No lock is ever held while polling or while calling the link,
   except the two taken only with `try_lock` (nobody waits for them): an
   interface's drain lock (rule 3) and a slot's flush lock, so that one
   processor at a time sends a connection's segments, in the order they
   were built (two processors flushing one slot sent them out of order).

## Acknowledgements

- In-order data is acknowledged at the end of `step()`, combined, but at
  least one ACK for every two full segments (RFC 5681 §4.2), and on data
  going out if there is any.
- An out-of-order segment, and any segment with SYN, FIN or RST, is
  acknowledged at once: each produces its own ACK in the flush, so the
  peer's fast retransmit (three duplicate ACKs) works and a single loss
  doesn't wait for the peer's retransmission timer.
- A window update goes out when the advertised window was zero or small and
  a read freed at least min(MSS, half the receive ring) (RFC 9293
  §3.8.6.2.2), so a reader that fell behind doesn't depend on the peer's
  persist timer. A one-byte zero-window probe is answered with an ACK and
  not taken.

## Settings: every default in one place

Every number TCP tunes (handshakes, retransmission, ramp-up, buffers,
TIME-WAIT) is a named setting with a default, read from `etc/tcp.conf`
(from `Src/tcp.conf`) when `netstack` starts, as `etc/network.conf` is: no
number in the state machine or the table is a literal. Times in
milliseconds, sizes in bytes.

```
# etc/tcp.conf: TCP's settings (name value); a missing name keeps its default
connect_timeout      75000    # SYN-SENT: give up connecting (R2 for a SYN, RFC 9293: >= 3 min recommended; shorter here)
syn_retries          5        # SYN or SYN-ACK sent at most this many times again
handshake_timeout    75000    # SYN-RECEIVED: a half-open connection is dropped silently
initial_rto          1000     # RFC 6298 (1 s), until the first round-trip sample
min_rto              200      # RFC 6298 says 1 s; 200 ms as Linux, for a LAN
max_rto              60000
syn_retry_rto        3000     # RTO once established if the SYN was retransmitted (RFC 6298 §5.7)
retransmit_timeout   100000   # R2: give up on unacknowledged data (RFC 9293: >= 100 s)
retransmit_warn      3        # R1: retransmissions before the next hop's MAC is asked for again
initial_window       4        # segments (RFC 5681's IW, between 2 and 4)
mss                  1460     # what this side announces (Ethernet)
default_peer_mss     536      # when the peer's SYN names none (RFC 9293 §3.7.1)
ack_every            2        # full segments before an in-order ACK goes out at once (RFC 5681 §4.2)
duplicate_acks       3        # fast retransmit after this many (RFC 5681)
send_buffer          16384    # per connection, at most 1073725440 (the largest TCP window)
receive_buffer       134217728
zero_window_probe    200      # first probe of a zero window, then doubling up to max_rto
time_wait            60000    # 2MSL
max_connections      65536    # at most (all ports); slots are made as connections need them
default_backlog      8        # finished handshakes a listener keeps until accepted
```

- **`tcp_settings.h/.cpp`** (pure, host-tested): a typed `TcpSettings` struct
  holding every value with its default, and the file's reader: a line is
  `name value`, `#` starts a comment; an unknown name, a value that isn't a
  number or is out of its range, and settings that contradict each other
  (`min_rto <= initial_rto <= max_rto`, buffers at most 65535 << 14 bytes, `mss` within an
  Ethernet frame) are errors of that line, which keeps its default. The
  module prints one boot line per error, as it does for `etc/network.conf`,
  and a line saying what it uses when something differs from the defaults.
- **Applied when `netstack` starts:** `configuration` reads `etc/tcp.conf`
  after `etc/network.conf`; the slots and their number come from
  `max_connections` then. A connection takes a copy of the settings when it
  is made, so it behaves the same from start to end.
- **Overridable per connection** where a program has reason to:
  `tcp_connect` and `tcp_listen` take optional buffer sizes and a connect
  timeout, within the same limits.
- **Visible:** `netstack::tcp_settings(TcpSettingsInfo&)` (open to programs,
  read-only) gives the values in use; `bin/ifconfig`-style listing with a
  small `bin/tcpconf` later if useful.

## The files

All in `Src/modules/netstack/` (in the folders `tcp/`, `ip/`, `link/` and `calls/`), one concern each, typed as the existing
protocol files are (`std::expected` for reading, `enum class` states and
results, `std::byte` spans).

### Pure (standard headers only, host-tested)

1. **`tcp_sequence.h`** (constexpr, header only): `SequenceNumber` with
   addition and wrap-around comparison (RFC 9293's, modulo 2^32).
2. **`tcp_segment.h/.cpp`**: `read(ipv4::Packet) -> std::expected<Segment,
   Refusal>` (header, flags, options: MSS read; window scale, SACK,
   timestamps, NOP and EOL skipped with length checks; checksum over the
   pseudo-header) and `write_header(segment span, Header)` in front of a
   payload already in place. The pseudo-header sum moves from `udp.cpp` to a
   shared `ipv4::pseudo_header_sum`, so UDP and TCP use one.
3. **`checksum`**: `Checksum::add` carries an odd byte over to the next call,
   so a payload copied from a ring that wraps at an odd offset can be summed
   in pieces and the one-pass claim holds.
4. **`tcp_timer.h/.cpp`**: RFC 6298 (SRTT, RTTVAR, RTO between `min_rto` and
   60 s, Karn's rule, exponential back-off; 3 s once established if the SYN
   was retransmitted, §5.7).
5. **`byte_ring.h/.cpp`**: a fixed ring of bytes over a buffer it is given:
   `write`, `peek(offset, span)`, `consume`, `read`.
6. **`tcp_connection.h/.cpp`**: the state machine (LISTEN, SYN-SENT,
   SYN-RECEIVED, ESTABLISHED, FIN-WAIT-1/2, CLOSE-WAIT, CLOSING, LAST-ACK,
   TIME-WAIT, CLOSED). Inputs: `on_segment(Segment, now)`, `send(bytes)`,
   `receive(span)`, `close()`, `abort()`, `on_time(now)`. Outputs: segments to
   send (header values and which range of the send ring), "ACK now" marks,
   events (connected, data, peer closed, reset, timed out). Its scope,
   written out:
   - MSS: min(the peer's, 1460); 536 when its SYN has none (RFC 9293 §3.7.1).
   - Congestion: `initial_window` segments (RFC 5681's IW), ssthresh starting
     at the peer's window, slow start, congestion avoidance, fast retransmit
     on three duplicate ACKs.
   - Sending: Nagle off (interactive use), the sender's silly-window
     avoidance kept; zero-window probes with back-off.
   - Giving up: `retransmit_warn` (R1), `retransmit_timeout` (R2),
     `connect_timeout` and `handshake_timeout` (defaults above; for a
     SYN); a SYN-RECEIVED that times out frees its slot without a reset.
   - Resets: in-window check, a challenge ACK for a SYN in a synchronized
     state (RFC 5961); never an RST in reply to an RST; an RST when data
     arrives after the application closed with unread data (RFC 2525).
   - TIME-WAIT: `time_wait` (2MSL), no buffers held.
   - A full card (`DEVICE_REFUSED`) counts as a lost segment, not an error.
7. **`telnet.h/.cpp`** (in `Src/modules/netterm/`): a generic RFC 854 server
   layer:
   - every option refused: only WILL (answered DONT) and DO (answered WONT)
     get an answer, WONT and DONT never (no negotiation loops, RFC 1143); a
     standard client then stays in its default line-by-line mode and echoes
     locally;
   - state kept across reads (IAC, CR then LF or NUL, `SB ... IAC SE` split
     over segments); `IAC IAC` is the byte 0xFF; `IAC IP` (Ctrl-C), `IAC DM`
     and other two-byte commands taken out;
   - input buffered up to a whole line before it goes to the terminal
     (`channels::inject` would end a partial line); `"\r\n"` and `"\r\0"`
     become `'\n'`;
   - output: `'\n'` as `"\r\n"`, a bare `'\r'` as `"\r\0"`, IAC doubled.

### Glue (in the module)

8. **`tcp_table.h/.cpp`**:
   - **Fixed slots, never freed:** a connection's number holds its slot and a
     generation (as `Ports` does), so a number of a closed connection never
     reaches the next one. Its two rings (`send_buffer`, `receive_buffer`, kernel heap) are taken
     when the slot is used and given back on entering TIME-WAIT or CLOSED,
     under the slot's lock; whoever takes the slot's lock checks the
     generation and four-tuple again.
   - **Lock order:** the table lock is taken and released before a slot's
     lock is taken, never the other way round; moving a connection into a
     listener's accept queue goes slot → table. Never a lock held while
     polling or sending (rule 5).
   - Slots made in blocks of 64 as connections need them, up to `max_connections` (all 65536 ports by default; 32 fixed slots until 2026-12-20). Only at that limit does a new connection take over the oldest TIME-WAIT slot,
     else is answered with RST; a SYN for a listener whose backlog is full is
     dropped silently (the client retries).
   - Listeners: a local address or any, a port, a backlog of finished
     handshakes. A TCP port space of its own: the free-port logic of
     `ports.cpp` moves into a shared `port_allocator`.
   - Owners: each connection and listener keeps the program that made it;
     `netstack` subscribes to `programs::TOPIC` and `step()` aborts an ended
     program's connections, so they never hang open waiting for a
     `netsockets` call that doesn't come.
   - The earliest deadline, wrap-safe (`uptime::milliseconds` wraps modulo
     2^32), under the table lock: `step()` walks the slots only when it is due.
9. **`deliver`**: a ping (ICMP echo) to `echo_replies`, sent by `step()`; TCP to `tcp_table.receive`, only for this host's unicast
   addresses (no reply of any kind to a broadcast); a segment for no
   connection or listener queues an RST (unless it is one).
10. **`transmit`**: split into the IPv4 part (route, header, link) and the
    protocols on top, so UDP and TCP share it.
11. **Exports (modules only):** `tcp_listen`, `tcp_accept`, `tcp_connect`,
    `tcp_send`, `tcp_receive`, `tcp_close`, `tcp_abort` (all within the 15
    characters and 8 argument words; `tcp_connect`, the largest, takes 5).
    Results fit 32 bits: `tcp_listen`, `tcp_accept`, `tcp_connect`,
    `tcp_send` and `tcp_receive` return 0 or an error + 1, with what they
    give (the listener, the connection, the byte count: 0 once the peer
    closed) in an out struct, as `netsockets::receive` does; the caller's
    overloads (`Src/cpp/interfaces/netstack.cpp`) make them
    `std::expected<..., TcpError>`: `enum class Connection`, `Listener`.

### Sockets and the terminal

12. **`netsockets`:** stream sockets with handles of their own: `listen` ->
    `Listener`, `accept` -> `std::expected<Stream, Error>`, `connect`,
    `write`, `read`, and `close_stream` (an export named `close` taking a
    `std::uint32_t` would have the mangled name of the datagram `close`).
13. **`netterm`:** one `serve` loop serves both the UDP port and a telnet
    listener for the same terminal: one consumer of the terminal's output
    (`channels::take_output` moves it out, so two servers would steal from
    each other) and one processor (the boot already keeps three busy). One
    telnet client at a time; a new connection replaces the old one. Under
    QEMU without root: `hostfwd=tcp::2323-:23`.

## Efficiency

- **Per segment sent:** no allocation; one copy from the send ring into the
  frame on the stack; the checksum in the same pass (the carrying
  `Checksum`).
- **Per segment received:** the driver's copy into the receive frame (as
  now), one copy into the receive ring, one out to the reader; pure ACKs
  and duplicates copy nothing more.
- **Acknowledgements:** combined for in-order data, immediate where TCP's
  loss recovery needs them.
- **Timers:** one earliest deadline; nothing walks the slots between
  deadlines.
- **Locks:** per slot for its state and rings; the table lock only for
  lookups; one drainer per interface instead of every waiter fighting over
  the card.
- **Memory:** a slot is small; its rings (16KB to send, 64KB growing to 128MB
  to receive with the defaults; 1MB until 2026-12-22) are taken only while its connection is
  open. 65536 slots at most by default (as many as there are ports), made
  in blocks of 64 as connections need them (32 fixed slots until
  2026-12-20: Claude Code's Node with its open connections, and short
  `qtalk` connections in TIME-WAIT, used them up; with 1MB receive rings
  taken at once, the kernel heap, 32MB in the 32-bit image, held only about 26).
  A connection's receive ring starts at 64KB (`TcpTable::FIRST_RECEIVE_RING`)
  and doubles, up to `receive_buffer`, whenever more than half of it holds
  what the program hasn't read (`grow_receive`, after each segment:
  `ByteRing::move_to` keeps the unread bytes and the out-of-order pieces);
  the window scale the SYN offers is the one for `receive_buffer` (11 for
  128MB: windows in steps of 2KB). A ring that can't grow (no heap left)
  stays as it is. Both buffers may be set up to the largest window a
  header can say, 65535 << 14 (`tcp::MAX_BUFFER`). Tested:
  5MB over loopback in 246 ms, the ring growing from 64KB to 1MB. `netstack` (91KB now) stays well under
  the modules' 128KB limit.

## Testing

- **Host tests, kept in the repository** (`tools/tests/` with a script that
  builds and runs them; the protocol tests now in `Output/` move there too,
  since `./clean.sh` removes `Output/`):
  - sequence arithmetic across the wrap; the carrying checksum against the
    one-piece sum at every odd split;
  - segments read and written against real ones captured from QEMU's user
    network (`filter-dump`), byte for byte, including a Linux SYN's options;
  - the RTO estimator against RFC 6298's rules;
  - the byte ring at its edges;
  - **two `tcp_connection`s through a simulated link** that loses,
    duplicates, delays and reorders: handshakes (also simultaneous open),
    transfers of a few megabytes compared by checksum, every closing sequence,
    resets and challenge ACKs, a zero window reopening, back-off until giving
    up; **one loss in a burst of ten recovered by fast retransmit, not by the
    timer**;
  - the settings reader: defaults, every name, comments, unknown names,
    bad numbers, out-of-range and contradicting values;
  - the telnet layer: a line split across segments, IAC split across reads,
    Ctrl-C, `IAC IAC`, negotiation answered without loops.
- **In QEMU** (temporary startup lines, as before). QEMU's user network
  answers with its own TCP (BSD-derived, slirp), not Linux's: a run over a tap
  device to the host's own stack covers a real Linux peer.
  - `data/test/tcptest echo` against a host client through `hostfwd=tcp:...`: many
    connections, a 1MB transfer each way compared by SHA-256;
  - the same while `nettermd` and a second waiter poll the card (one drainer);
  - `data/test/tcptest send` from QOS to a host server; the first segment to a next hop
    whose MAC isn't known yet;
  - more than 32 connections within 2MSL, QOS closing first (slot takeover);
  - a reader that pauses until the window closes, then reads (window
    update);
  - a program that ends without closing (its connections aborted);
  - retransmission end to end: a test-only switch in the link that drops
    every Nth frame (taken out again), the transfers still correct;
  - Linux's `telnet` on the host to the served Lua: lines in, answers out;
  - an `etc/tcp.conf` with short timeouts and small buffers on an image copy:
    the boot lines show them, connections time out and slots fill as set.

## Steps (each one its own commit)

1. The pure pieces (`tcp_sequence`, `tcp_segment` with the shared
   pseudo-header sum, the carrying `Checksum`, `tcp_timer`, `byte_ring`,
   `tcp_settings` with `Src/tcp.conf`) and the host-test location in the
   repository.
2. `tcp_connection` and its simulated-link tests. Most of the work and most
   of the risk; nothing in QEMU yet.
3. The receive and polling rules on the existing stack first (`step()`, one
   drainer per interface, neighbours learned from IPv4, `deliver` never
   sending): UDP keeps working, tested in QEMU, before TCP depends on it.
4. `tcp_table`, `deliver` and `transmit` for TCP, the exports; `data/test/tcptest`
   on module calls, the QEMU tests.
5. Stream sockets in `netsockets`; the programs moved onto them.
6. The telnet layer and `netterm`'s combined loop; a host telnet client.

## Risks

- **Time only advances while something calls `step()`:** solved since: the boot
  processor's background work does (`step_in_background`, `stack.cpp`), also
  with no waiter at all, and `e1000` and `r8169` have interrupts.
- **Initial sequence numbers:** RFC 6528: a secret from QKernel's module
  `randomness` (the TSC if it has no seed), mixed with the four-tuple.
- **The state machine is the risky part:** that is why it is pure and tested
  against itself under loss before it meets a network.

## Status and what changed while building it

All six steps are built (`Modules.md`: `netstack`, `netsockets`, `netterm`;
`UserPrograms.md`: `tcptest`, `nettermd`); the host tests are in
`tools/tests/` (`tools/tests/run.sh`). What differs from the plan above,
and why:

- **A partial ACK in fast recovery goes back to SND.UNA.** Plain Reno can't
  pass the plan's own test ("one loss in a burst of ten recovered by fast
  retransmit, not by the timer") between two QOS stacks: the receiver drops
  everything after the hole, so the rest of the burst is lost too and only
  the timer would resend it. Now the partial ACK that ends fast recovery
  also sets SND.NXT back to SND.UNA, so the rest goes again at once within
  the window. Against a receiver that reassembles (Linux) this only costs
  some resent bytes when several segments of one window were lost.
- **Zero-window probes are an ACK one before SND.UNA** (as Linux sends them),
  not a byte of data: every receiver answers it with an ACK, and nothing
  has to be undone when the window opened meanwhile.
- **FIN-WAIT-2 ends after `time_wait`** when the peer never sends its FIN
  (else the slot would stay for good once the application closed).
- **One test program, `data/test/tcptest`** (`echo`, `send`, `bounce`, `leave`),
  instead of `bin/tcpecho` and `bin/tcpsend`: a directory held 25 files,
  and `bin` was full with the ports' programs.
- **`tcp_unlisten` and `netsockets::close_listener`, `abort_stream`** were
  missing from the list of exports; `tcp_connect` takes 4 argument words
  (the setup, with the buffers and the timeout, and the info), not 5.
- **The send flush has a lock of its own** (rule 5 above).
- **`netterm::serve(port, telnet_port, terminal)`** takes the telnet port
  (0: none); `mods/startup` runs `nettermd 2323 6 23`.

Known limits: no SACK, so a sender learns of one gap per round trip; no
timestamps or keep-alive; time only advances while something polls (since
2026-12-19 the boot processor does, at every tick).

## Large windows (2026-12-16)

The E-350 downloaded at 0.8 MB/s: it answers after some 8 ms while it is
receiving (programs share its one core and look at the card in turn), and
with a window of 16KB that is all that can arrive per answer. So
`receive_buffer` became 1MB (128MB since 2026-12-22), which took:

- **Window scaling** (RFC 7323 section 2): the option in both SYNs, the shift
  as small as the receive buffer allows (5 for 1MB, 11 for 128MB); without it in the
  peer's SYN, windows of at most 64KB as before. A SYN's own window is
  never scaled.
- **Out-of-order segments kept** in the receive ring, at their place after
  the gap (`ByteRing::place`, `extend`), at most 32 pieces, with a FIN among
  them remembered. Each is still answered with a duplicate ACK; the segment
  that closes the gap is acknowledged at once, with all behind it.
- **More receive descriptors:** 1024 in `r8169` (64 before), 256 in `e1000`
  (32): what arrives between two looks has to fit there, up to a whole
  window. With 256 the E-350's card overran while mplayer drew a picture
  for some 35 ms, and that chip then receives nothing any more: `r8169` now
  sees an overrun in the interrupt status and restarts the card. With 1024
  it downloads at 11.5 MB/s beside a film that takes 70% of the core.
- **Pure ACKs carry the highest sequence number sent**, not SND.NXT: after a
  timeout on both sides SND.NXT has gone back on both, each then refused
  the other's ACKs as old, and the connection gave up after 100 s. An old
  fault, found by the host test's lossy transfers with large buffers.
- **Slow start ends at the largest window the peer can say**, not at its
  SYN's.

Measured with `curl` into `/dev/null`, 60MB from the build machine: the
E-350 11.8 MB/s in each of five runs, which is what 100 Mbit/s carries (with
a buffer of 64KB between 3.0 and 11.6); QEMU 115 MB/s. A connection took its
buffers from the kernel heap when its SYN came (with 32 connections at
most 33MB); since then the receive ring starts at 64KB and grows (above).

## Waiting and interrupts (2026-12-19)

Decided by the user: a card's interrupt goes to the boot processor, which
does the stack's work; a waiting flow is named by its program's number and
its thread id (the first thread: `MAIN`), and woken by whoever notices.

- **QKernel**: `threads::prepare_wake`, `wait_for_wake`, `cancel_wake`,
  `wake(program, thread)` (modules only, `qos/modules/threads.h`): a slot
  per waiting flow, under the lock of `wait_while`, woken by the program's
  end too. `tasks::wait_for` rests the whole time left (a wake ends it: a
  task's `is_woken`), no longer steps of 1 ms. Devices' interrupts:
  vectors 0x58-0x77 (`qos/kernel/device_interrupts.h`, QKernel's module
  `interrupts`: `attach` gives a vector and the MSI message for the boot
  processor); after the handler the boot processor runs its background
  work at once (`tick_functions::ask_for_background`). `pci::enable_msi`
  writes a device's MSI capability.
- **netstack**: `waiters.h`: who waits on which binding, connection or
  listener; `after_change` (a segment, a timer that fired, a close), a
  finished handshake (its listener) and a delivered datagram wake them.
  `stack::step()` is done by one processor at a time (a step asked for
  meanwhile is done by the one stepping); the boot processor steps in its
  background work (`uptime::in_background`). Every blocking loop waits
  through `waiters::wait`; while a card is polled (`NetworkDevice::is_polled`:
  no MSI) a wait ends after the old rest, and the flow steps itself.
  `netstack::wait` / `netsockets::wait`: several at once (libposix's
  `poll`).
- **Drivers**: `e1000` (QEMU's `e1000e`, the 82574L) and `r8169` (the
  E-350's RTL8168E-VL) take MSI and only acknowledge in the handler; the
  r8169 leaves its overrun bits out of the mask (they stay set until the
  restart) and acknowledges also when it finds its ring empty (an event
  left set lets no further message out). QEMU's `e1000` and `rtl8139` stay
  polled.
- **Loopback** has no interrupt, but needs no polling: a frame sent asks for
  a step (`stack::want_step`), which the step going on, or the call that
  sent it, does. Until 2026-12-30 it said `is_polled`, so that every wait
  on every machine looked again each 5 ms (some 700 wake-ups a second of
  the shared core, idle).
- **One wait for several modules** (2026-12-30): `netsockets::wait` also takes
  `fs`'s local sockets, the caller's events and its remote terminals
  (`sockets::Kind`). Each module only records the flow and says what is
  ready (`netstack::watch`, `fs::watch_sockets`, `channels::watch_remote`);
  `netsockets` does the sleeping (`waiting.cpp`, `Mixed`). `sbin/sshd`
  waits this way for the client, the terminal and `sbin/sudod` at once, and
  libposix's `poll` for network and local sockets. A remote terminal is a
  kind of its own rather than an event: a program has one mailbox, so of
  `sshd`'s threads one would take what another waits for.
- **Measured**, round trips to `probed` on one connection: QEMU `e1000e`
  0.23 ms (polled `e1000`: 0.38 ms; with the tick alone 10 ms); 4 MB in
  0.2 s. The E-350: 2.0 ms, as before; a ping takes as long (the router's:
  0.25 ms), and with MSI switched off 2.6-11.7 ms: the interrupt works, and
  some 1.8 ms lie in the card or its PHY (left as the firmware set it up),
  under either way of waiting. Not looked into yet.
