# POSIX sockets for programs

BSD sockets (`socket`, `bind`, `connect`, `send`, `recv`, `poll`,
`getaddrinfo`, ...) for programs, so that portable C and C++ code (ports,
small servers and clients) runs on QOS's network stack. Built (steps 1 to
5 below: names, the descriptor table, UDP and TCP sockets, `poll` and
`select`); the rest is open. It sits where the POSIX file calls are: in
**libposix** (`Src/user/compat/posix/`, `Output/libposix.a`), picolibc's OS layer.
QOS's own socket API stays `netsockets` (`qos/modules/netsockets.h`: typed
handles, `std::expected`); the POSIX layer is a translation on top of it,
never the other way round. Linux programs get the same sockets through
`bin/linux` (`LinuxPrograms.md`, "Sockets").

## What works, and the limits (2026-12-19)

Usable: TCP and UDP over IPv4, as client and server, blocking and
non-blocking, with `poll`/`select`, names through `etc/hosts` and DNS
(`etc/resolv.conf`). A program that doesn't want libposix calls the module
`netsockets` itself (`qos/modules/netsockets.h`, open to programs, typed
handles and `std::expected`; `Modules.md`): `open_client`/`open_server`,
`send`/`send_to`/`receive` for UDP, `listen`/`accept`/`connect`,
`write`/`read`/`close_stream` for TCP, `wait` for several at once; QOS's
own users of it: `tcptest`, `udpecho`, `udpsend`, `logger` and the library
`syslog`. What it lacks against libposix: names (no resolver: addresses
only), and the descriptor (no `read`/`write`/`poll` mixing sockets with
files). A waiting call uses no processor time: it is woken
when its socket changes (`Tcp.md`, "Waiting and interrupts"). Tried with
QOS's own programs (`probed`, `sshd`, curl, nginx, ELinks) and with BusyBox
`wget`, `nslookup` and `nc -l` as Linux programs, 32- and 64-bit.

Local sockets (`AF_UNIX` streams, `socketpair`) too: `local_sockets.cpp`,
a kind of its own on `fs`'s local sockets (`FsLayers.md`, "Local
sockets"), which `sockets.cpp`'s calls hand a local descriptor to.
- **Names:** a path is a name in `fs`, no file is made (`unlink` of it
  finds nothing, which programs ignore); an abstract name (a leading
  `'\0'`) is a name as well. `bind` takes it in `fs` at once
  (`EADDRINUSE` there, as Linux), `listen` lets `accept` take what comes;
  connecting to a name nobody has: `ENOENT` (a path), `ECONNREFUSED`
  (abstract). `socketpair` listens on a name of its own
  (`"\0socketpair N"`), connects, accepts and lets the name go again.
- **`SCM_RIGHTS`** (`sendmsg`/`recvmsg`): a memfd passes as a token for
  the receiver with its block's size (`shared_memory.h`; only its creator
  can pass it on), a connected local socket as its stream, a listening one
  as its listener (`fs::Passed`); each arrives as a new descriptor, with
  the first byte of the `sendmsg` that carried it. As many as the control
  buffer holds; the rest are dropped (`MSG_CTRUNC`). Other descriptors:
  `EINVAL`.
- **`SOCK_SEQPACKET`** (2026-12-20; `socket`, `socketpair`, and what
  `accept` takes from such a listener): messages kept whole on `fs`'s
  streams, each sent as a 4-byte length and its bytes, passed things with
  the length's first byte. A send is one whole message (once begun it is
  finished, also without blocking: `EAGAIN` only while nothing went out);
  a receive one whole message, what doesn't fit dropped (`MSG_TRUNC` in
  `recvmsg`). Passed on (`SCM_RIGHTS`) it stays one: libposix puts that in
  `fs::Passed::pages`, which `fs` leaves alone for streams and listeners.
  `SO_TYPE` says which. Both ends must be libposix's (a QOS program, or a
  Linux one through `bin/linux`). `data/test/unixtest` and `linux_unix`
  check it, and the same checks pass on Linux. Not there: `SO_PASSCRED`
  and `SCM_CREDENTIALS` (`ENOPROTOOPT`).
- **Waiting:** as for network sockets: `fs::wait_sockets`, also in `poll`
  (with network sockets in the same `poll`, the wait is `netsockets`', which
  waits for both: `Docs/Tcp.md`, "One wait for several modules").
- **Not there:** datagrams (`SOCK_DGRAM`), `MSG_PEEK`
  (`fs` can't look without taking), `MSG_WAITALL` (a receive stops at
  passed things), a half close (`shutdown(SHUT_WR)` only stops this side),
  `SO_PEERCRED`.
- **Tested** by `data/test/unixtest` (plain C, the same results on Linux:
  `socketpair`, a path's name taken, nobody listening, `fork` and a client
  passing a memfd it filled and a socket it then writes over, `poll`,
  `fstat` and `mmap` of the received memfd): 15 checks, 32- and 64-bit.

Limits, as built:

- **Tables**: descriptors per program as `RLIMIT_NOFILE` allows (files and
  sockets together, below); for the whole machine 32 UDP sockets
  (`netsockets`), 32 UDP bindings and 16 listeners (`netstack`), fixed;
  streams (`netsockets`) and TCP connections (`max_connections`,
  `etc/tcp.conf`) made as needed, up to 65536.
- **A socket belongs to the program that opened it** (`netsockets` checks
  the caller's number): a copy made by `fork` (`COPY_PROGRAM`) can't use
  its parent's sockets. Not tried.
- **`connect` waits for the handshake** also on a non-blocking socket (no
  `EINPROGRESS`), at most `connect_timeout` (75 s); the program's own
  timeout is `SO_SNDTIMEO` only.
- **Not there**: IPv6 (the headers declare it; `socket` says
  `EAFNOSUPPORT`), raw and ICMP sockets,
  multicast, out-of-band data, `ioctl`'s `FIONREAD`/`FIONBIO`,
  the interface list through netlink or `SIOCGIFCONF` (`getifaddrs` works
  in QOS's programs).
- **Linux programs besides** (`LinuxPrograms.md`): `epoll` since 2026-12-20 (poll underneath); only a
  child's end (`SIGCHLD`) ends a wait (`EINTR`); `MSG_WAITALL` may give less; glibc reads
  `/etc/services` and `/etc/protocols`, which QOS has none of (a service
  by name fails: by number it works), and TLS wants the CA certificates
  where Linux keeps them (a link in `etc/links.conf`, `TextBrowser.md`).

## What programs get

- **Headers** (in `Src/user/compat/posix/include/`, found ahead of picolibc's, as
  `sys/resource.h` is): `<sys/socket.h>`, `<netinet/in.h>`, `<netinet/tcp.h>`,
  `<netdb.h>`, and `<arpa/inet.h>` (picolibc's, which has only the
  byte-order macros, through `#include_next`, plus `inet_pton`, `inet_ntop`,
  `inet_addr`, `inet_aton`, `inet_ntoa`). Types and constants with Linux's
  values (`AF_INET` 2, `SOCK_STREAM` 1, `SOCK_DGRAM` 2, `sockaddr_in` with
  port and address in network order), so ported code needs no changes.
  `<poll.h>` and `<sys/select.h>` are picolibc's (`<poll.h>` through a
  wrapper that first includes the `sys/_types.h` it forgets), implemented in
  libposix. `SOMAXCONN` is 64, the most `netstack` keeps; `listen` caps a
  larger backlog, as Linux does.
- **Calls:** `socket`, `bind`, `connect`, `listen`, `accept` (and `accept4`
  with `SOCK_NONBLOCK`), `send`, `recv`, `sendto`, `recvfrom`, `read`,
  `write`, `close`, `shutdown`, `getsockname`, `getpeername`, `setsockopt`,
  `getsockopt`, `fcntl` (`O_NONBLOCK`, read with `F_GETFL` and changed with
  `F_SETFL`), `poll`, `select` (a zero `timeval` as a readiness test),
  `getaddrinfo` (`AF_UNSPEC`, `AF_INET`; `AI_NUMERICHOST`, `AI_PASSIVE`),
  `freeaddrinfo`, `gai_strerror`, `getnameinfo` (`NI_NUMERICHOST`,
  `NI_NUMERICSERV`), the old `gethostbyname` (`struct hostent` with
  `h_addrtype`, `h_length`, `h_addr_list`: much code still uses it),
  `gethostname` (the host's name: see "Names"), and the address conversions
  above. `send`'s `MSG_NOSIGNAL` is defined (Linux's value) and is the only
  behaviour anyway. stdio on
  a socket works as on a file (`fdopen`: picolibc's buffering over
  `read`/`write`).
- **Interfaces** (`interfaces.cpp`, `<ifaddrs.h>`, `<net/if.h>`):
  `getifaddrs`/`freeifaddrs` and `if_nametoindex`/`if_indextoname`, from
  `netdev`'s devices and `netstack`'s settings, as `bin/ifconfig` shows
  them. An interface is named after its driver and number (`e1000_0`), its
  index is its place in `netdev`'s list from 1. One entry per IPv4 address
  (`sockaddr_in` address, netmask, and the broadcast address worked out from
  them), one with `ifa_addr` null for a device without an address; flags
  `IFF_UP` (it has settings, with `IFF_BROADCAST`) and `IFF_RUNNING` (its
  link is up). The loopback device is one of them (`loopback_0`, without
  `IFF_LOOPBACK`); no `AF_PACKET` entries. The C library links
  `netdev` and `netstack` only into programs that call these.
  `data/test/socktest` checks them (also with `local`).
- **IPv6: declared, not supported.** Code that handles both families must
  compile, so the headers have IPv6's types and constants (`AF_INET6`,
  `struct in6_addr`, `struct sockaddr_in6`, `IN6ADDR_ANY_INIT`,
  `in6addr_any`, `struct sockaddr_storage`, `INET6_ADDRSTRLEN`) with Linux's
  layouts; at run time `socket(AF_INET6, ...)` fails with `EAFNOSUPPORT`,
  `getaddrinfo` returns only IPv4 for `AF_UNSPEC` and `EAI_FAMILY` for
  `AF_INET6`, and `inet_pton`/`inet_ntop` do handle the IPv6 text form
  (pure code, and programs format addresses with them).
- **Left out at first:** `AF_UNIX` (there since 2026-12-19, above), raw
  sockets, the control data of `sendmsg` and `recvmsg` (`SCM_RIGHTS` on
  local sockets since then), `SO_LINGER` (accepted, no effect), out-of-band data, signals (`SIGPIPE`: a write to
  a closed connection fails with `EPIPE`, as with `MSG_NOSIGNAL`).

## The design

### One descriptor table, several kinds

`descriptors.cpp` owns the table, as long as `RLIMIT_NOFILE` allows (1024 by
default, up to 1048576 with `setrlimit`; 35 fixed until 2026-12-20): it and
every kind's table by open file are `PerFile` tables (`per_file.h`), made in
blocks of 128 as numbers are used, records that never move, read without a
lock (Node with its epoll, eventfds, pipes and sockets ran out of 35). It hands out the lowest free number, keeps
`O_NONBLOCK` for every descriptor, and dispatches `read`, `write`, `close`,
`lseek`, `isatty`, `fstat`, `fcntl` (and `poll`'s question) to the
descriptor's kind, a table of function pointers (`descriptors::Operations`).
Each kind keeps its own state, indexed by the open file, which several
descriptors can lead to (`dup`, `dup2`). Because the table only holds
pointers, a program that never calls `socket` doesn't link the socket code,
nor (`--as-needed`) the module `netsockets`. A program that does gets the
module's import library from QOS's C library (`-lc`, `Docs/Build.md`:
`netsockets` and `randomness` `AS_NEEDED` in its group, as `channels` and
`fs`), so it names nothing itself. Programs and port recipes written before
that name them anyway (`target_link_libraries(NAME PRIVATE netsockets)`;
`-DCMAKE_EXE_LINKER_FLAGS=-Wl,--no-as-needed,-lnetsockets,-lrandomness,--as-needed`
in `ports/curl.sh`, for configure checks that link): harmless.

| File | Concern |
|---|---|
| `descriptors.h/.cpp` | the table and the calls that only dispatch |
| `files/files.h/.cpp` | two kinds: the standard streams (0, 1, 2) and files on `fs`; `open`, `stat`, `unlink`, ... |
| `sockets/sockets.cpp`, `sockets/detail/socket_*` | the socket kind: every socket call, on `netsockets`; in `detail/` a socket's state, its transfers, options and descriptor kind |
| `sockets/local_sockets.cpp`, `sockets/detail/local_*` | `AF_UNIX`, on `fs`'s local sockets |
| `sockets/socket_addresses.cpp` | `sockaddr_in` and `netsockets::Endpoint` both ways (pure: host-tested) |
| `sockets/socket_errors.cpp` | `netsockets`' results to `errno` (pure: host-tested) |
| `readiness.cpp` | `poll` and `select` |
| `sockets/addresses.cpp`, `address_text.cpp` | `inet_pton`/`ntop`/... |
| `sockets/names.cpp`, `hosts_file.cpp`, `services.cpp`, `third_party/musl` | `getaddrinfo` and friends, DNS |
| `sockets/host_name.cpp`, `files/text_files.cpp` | `gethostname`, `uname`; small text files |

### A socket's state

POSIX makes a socket first and gives it addresses later; `netsockets` wants
everything when the handle is made. So a socket is lazy:

```
SocketState: type (datagram or stream), stage, the netsockets handle once
there is one (Socket, Listener or Stream), local and remote endpoint,
O_NONBLOCK, SO_RCVTIMEO/SO_SNDTIMEO, a pending error (SO_ERROR)
```

| Stage | Reached by | netsockets |
|---|---|---|
| created | `socket()` | nothing yet |
| bound | `bind()` | nothing yet (the address is checked when the handle is made) |
| UDP open | `bind()`, or the first `sendto()`/`recvfrom()` of an unbound one | `open_server(local)`, on a free port libposix picks if 0 |
| UDP connected | `connect()` on a datagram socket | `open_client(remote, local)` (a free port picked here too); `connect` again replaces it, `AF_UNSPEC` goes back to open |
| listening | `listen()` | `listen(local, backlog)`, on a free port libposix picks if 0 |
| connected stream | `connect()` on a stream socket, or `accept()` | `connect(...)`, or the `Stream` `accept` returned |
| ended stream | `shutdown(SHUT_RDWR)` | the stream closed: reads give 0, writes `EPIPE` |

**Free ports are libposix's choice** (49152 and up, starting at a random
one from `getentropy` for each socket, as RFC 6056's algorithm 1, the next
one tried if `netsockets` refuses, 64 tries), so a socket's port is always known for `getsockname` without
asking the stack; a stream's local endpoint comes with it (`StreamInfo`).
The cost: a refused open doesn't say why, so a `bind` to a port that is
taken and one to an address that isn't this host's both give
`EADDRINUSE`.

### The calls, mapped

- **Datagrams:** `sendto` → `send_to`, `send` on a connected one → `send`,
  `recvfrom`/`recv` → `receive` (the source into the `sockaddr`); a
  datagram longer than the buffer is truncated (`MSG_TRUNC` reports its
  size, as Linux).
- **Streams:** `send`/`write` → `write` (returns what was taken; a full
  buffer blocks, or `EAGAIN` with `O_NONBLOCK`), `recv`/`read` → `read`
  (0 once the peer closed), `MSG_PEEK`, `MSG_WAITALL`, `MSG_DONTWAIT`;
  `shutdown(SHUT_RDWR)` closes the stream (the end goes out),
  `shutdown(SHUT_RD)` only marks the descriptor, `shutdown(SHUT_WR)` stops
  writing but can't send the end yet while reading goes on (`netsockets`
  has no half close: see below); the end goes out at `close`.
- **Blocking:** every blocking call passes a timeout down: `O_NONBLOCK` is 0
  (`EAGAIN`/`EWOULDBLOCK` when nothing is there), `SO_RCVTIMEO`/
  `SO_SNDTIMEO` their value, else "for good" (a loop of one-second waits).
  `connect` always blocks, also with `O_NONBLOCK`: it then succeeds at once
  rather than with `EINPROGRESS`, which POSIX allows; the socket is writable
  right away.
- **Options:** `SO_REUSEADDR` and `SO_BROADCAST` accepted (no effect yet),
  `TCP_NODELAY` accepted (Nagle is off anyway), `SO_RCVTIMEO`/`SO_SNDTIMEO`
  kept, `SO_RCVBUF`/`SO_SNDBUF` kept and reported but not used (the sizes are
  `etc/tcp.conf`'s), `TCP_KEEPIDLE`, `TCP_KEEPINTVL` and `TCP_KEEPCNT` kept,
  `SO_LINGER`, `SO_REUSEPORT`, `SO_KEEPALIVE`,
  `SO_RCVLOWAT` and `SO_SNDLOWAT` accepted, `SO_ERROR`, `SO_TYPE` and
  `SO_ACCEPTCONN` readable; anything else `ENOPROTOOPT`.
- **Names:** `getsockname` from the socket's local endpoint, `getpeername`
  from its remote one (`ENOTCONN` without).
- **`errno`:** `NO_INTERFACE`/`NO_ROUTE` → `ENETUNREACH`, `NO_NEIGHBOUR` →
  `EHOSTUNREACH`, `TOO_BIG` → `EMSGSIZE`, `DEVICE_REFUSED` → `ENOBUFS`, a port
  taken → `EADDRINUSE`, an address not this host's → `EADDRNOTAVAIL` (also
  for `listen`: netsockets says why it refused, and only a taken port
  makes it try another when it picks the port); for
  streams refused → `ECONNREFUSED`, reset → `ECONNRESET`, timed out →
  `ETIMEDOUT`, written after the end → `EPIPE`; a descriptor that isn't a
  socket → `ENOTSOCK`.

### `poll` and `select`

Each kind answers "ready now?" without waiting
(`descriptors::Operations::readiness`); `poll` asks every descriptor and, if
none is ready, asks again until one is or the time is up. **Since 2026-12-19**
it waits between rounds on its sockets (`Operations::wait_on`, the
netsockets socket, stream or listener behind one; `netsockets::wait`: woken
when one changes, `Docs/Tcp.md`, "Waiting and interrupts"), with other
kinds among them (a console, a pipe) at most a rest's length, and without
sockets it rests as before (local sockets: `wait_on` says whose wait,
`descriptors::WaitThrough`, and `fs::wait_sockets` is theirs; `readiness.h` splits it in two, what is ready
and what to wait on, and the wait, for `bin/linux`'s lock). Before:
resting 200 µs, later up to 5 ms,
between rounds (the system call `YIELD` with a time: the core naps, or on a
shared core the other programs run, `Docs/Cooperative.md`; it spun before,
taking the whole core); every round's zero-timeout `netsockets` calls also do
the network stack's work. `socktest` passes on a core of its own and on a
shared one (with `Sharing::ALLOWED` and `SMP=2`). For a socket the question is
a call with timeout 0: a datagram, stream bytes (up to 4KB), the end of the
stream or a connection a listener accepted, taken in that way, are kept with
the socket for the call that wants them (`MSG_PEEK` uses the same store). A
connected stream is writable unless `SHUT_WR`; a reset shows as
`POLLERR`/`POLLHUP` and `SO_ERROR`. `select` is `poll` over its sets
(`FD_SETSIZE` 64; an error or the end counts as readable; nothing is ever
exceptional). Files are always ready; standard input is when its terminal has
something (`channels::available`), always if it is a file.

### Names: `getaddrinfo`

`gethostname` gives the host's name from `etc/hostname` (one line;
`qos` without the file); it and `uname` are in `host_name.cpp`, apart from
the lookups, so that a program that only asks its own name (`sh`) doesn't
link the resolver and the modules it needs.

Names are resolved by a list of sources (`SOURCES` in `names.cpp`), tried
in order, each a function of its own; the first that has the name answers:

1. **a numeric address** (`inet_pton`), unless `AI_NUMERICHOST` already said
   so;
2. **`etc/hosts`** (from `Src/hosts`), Linux's format: `address name
   alias...` per line, `#` starts a comment, IPv6 lines skipped; names
   compared without regard to case; read on every lookup (it is small, and an
   edit counts at once). The default file:
   ```
   127.0.0.1   localhost
   10.0.2.2    host gateway     # QEMU's host on its user network
   ```
3. **DNS**, if there is an `etc/resolv.conf` (from `Src/resolv.conf`:
   OpenDNS, `nameserver 208.67.222.222` and `208.67.220.220`; up to 3
   nameservers, `search`/`domain`, `options ndots: timeout: attempts:`,
   Linux's format). Without the file
   this source is skipped: musl would ask 127.0.0.1 and wait out its
   timeout. The resolver is musl's (1.2.5, the C library of Alpine Linux;
   `third_party/musl`, MIT, `README.qos.md` there): its own files, compiled
   as C into libposix (`tools/build_lib.sh`, `MUSL_FLAGS`, with a header of
   glue, `musl_qos.h`): the query (`res_mkquery.c`), sending it to every
   nameserver at once and taking the first good answer (`res_msend.c`:
   UDP, a TCP retry for a truncated answer, a retry after half the timeout,
   5 s and 2 attempts by default), reading `resolv.conf` (`resolvconf.c`)
   and the answer (`dns_parse.c`, `dn_expand.c`), and the DNS part of its
   `lookup_name.c` with QOS's entry, `__qos_lookup_dns` (A records only:
   `AF_INET`). Two changes, both marked `QOS:`: the query ID from
   `getentropy` instead of the clock's nanoseconds, and nameservers IPv4
   only. What protects it: an answer counts only from a nameserver it
   asked, to the socket's port, with the query's ID (16 random bits) and a
   good `rcode`; the socket's port is random per query (16 bits more,
   RFC 6056, `sockets.cpp`); a CNAME is taken as the canonical name only if
   it is a valid host name; the parser bounds every read by the answer's
   length and ends compression loops. Not protected: a nameserver or a
   network that lies (no DNSSEC: TLS still checks a name against its
   certificate). The errors: no answer in time or `SERVFAIL`: `EAI_AGAIN`;
   `NXDOMAIN`: `EAI_NONAME`; a name without an IPv4 address: `EAI_NODATA`
   (`-5`, as glibc's); another refusal: `EAI_FAIL` (`gethostbyname`:
   `TRY_AGAIN`, `NO_DATA`, else `HOST_NOT_FOUND`). A lookup takes musl's
   buffers on the stack (about 12 KB), fine on a thread's 256 KB.

`getaddrinfo` (one result per address and socket type asked for; the service
numeric or one of 16 well-known names (`services.cpp`);
`AI_PASSIVE` gives 0.0.0.0), `gethostbyname` (a static `hostent`, as POSIX
has it) and `getnameinfo` (an address back to its first name in
`etc/hosts`, else numeric; `NI_NUMERICHOST` always numeric) are built on the
list. The `etc/hosts` reader is pure (text in, entries out) and
host-tested. Only `AF_INET`.

A program that looks names up therefore uses sockets and `getentropy`:
QOS's C library brings their modules' import libraries (`netsockets`,
`randomness`) `--as-needed` (`tools/make_toolchain.sh`).

`localhost` is 127.0.0.1, `netstack`'s loopback device (since 2026-12-20,
`Src/modules/netstack/link/loopback.h`): a `NetworkDevice` whose frames come
back, registered in `netdev` as `loopback 0` and configured `127.0.0.1/8` in
`etc/network.conf`; routing, ARP and TCP work over it without a case of
their own. A connection to the machine's own network address doesn't go
through it yet. `connect` waits for the handshake also with `O_NONBLOCK`
(there is no asynchronous connect in `netstack`/`netsockets` yet): a
program that connects to its own listener with a full backlog waits until
the connect timeout.

## What it needs from the modules

Nothing for what is built: `netsockets` as the TCP plan left it (datagram
sockets, `listen`/`accept`/`connect`/`read`/`write`/`close_stream`, every
waiting call with a timeout, 0 "only what is there", `StreamInfo` with both
endpoints) carries all of it; what looked like module changes (a free port
for a datagram socket, a socket's local port, one readiness call over many
handles, an asynchronous connect, per-socket sizes) are done in libposix
as described above. What still needs the modules, for later:

1. **A half close** in `netsockets` (`shutdown(SHUT_WR)`: the end of the
   stream out, reading goes on), for programs that signal the end of their
   request that way and then read the answer.
2. ~~A loopback device~~: done, in `netstack` (127.0.0.1 between programs).
3. ~~Whether a channel's `read` would wait~~: done, `channels::available`;
   `poll` on standard input is truthful (a file: always ready).

## Testing

- **Host tests** (`tools/tests/`, as the TCP plan puts them): `inet_pton`/
  `inet_ntop` against Linux's answers for the same strings (also the
  malformed ones), `sockaddr_in` ↔ endpoint, the `getaddrinfo` parts that
  are pure (numeric hosts, services, `etc/hosts` text), the `errno` table.
- **Host tests** `tools/tests/run.sh names sockets`: the address
  conversions against glibc, `etc/hosts`, services, `sockaddr_in` ↔
  endpoint, the `errno` table.
- **Host test** `tools/tests/run.sh dns`: musl's resolver as libposix builds
  it (musl's files compiled as C, its network and `resolv.conf` replaced by
  `tools/tests/dns_stubs.c`), under the sanitizers: answers (addresses, a
  CNAME, `NXDOMAIN`, `SERVFAIL`, `REFUSED`, none, IPv6 only, 60 addresses),
  malformed answers (cut off at every length, lengths past the end, an A
  record of 5 bytes, 60000 answers claimed, a CNAME pointing at itself or
  past the end, one over 255 characters), names (empty, too long, empty
  labels, a trailing dot, the query's bytes), 64 queries' IDs, and 200000
  random or randomly changed answers: 74 checks.
- **`data/test/dnstest`** against a hostile nameserver:
  `tools/tests/dns.sh` (`UserPrograms.md`, `dnstest`) runs it in QEMU with
  `tools/tests/dns_host.py` as the whole network (QEMU's socket backend),
  which answers ARP and plays the nameserver: forged answers with the wrong
  ID, from another port or another address, before the real one (the real
  one taken), only forged ones (50 per query: nothing taken), malformed
  ones, a truncated answer (the TCP retry refused: `EAI_AGAIN` after the
  timeout), `SERVFAIL`, `NXDOMAIN`, silence; its log shows every query's ID
  and source port. On QEMU's e1000e: its older e1000 model, after such a
  burst of 100 frames, holds the next frame back until the guest sends
  one (seen with the same driver; extra register reads in the driver make
  it go away, so it is a timing matter inside QEMU), which costs the next
  lookup one retry (2.5 s).
- **`data/test/socktest`** (as `data/test/stdiotest` for stdio; `test/` because `bin`
  is full): 65 checks in QEMU against `tools/tests/socktest_host.py`
  through `hostfwd` (`tools/tests/socktest.sh` runs both; the program must
  be started from a temporary line in `mods/startup`): errors without the
  network (`EAFNOSUPPORT`, `ENOTSOCK`, `EBADF`, `EDESTADDRREQ`,
  `EADDRINUSE`, `EAGAIN` with `O_NONBLOCK`, `MSG_DONTWAIT` and
  `SO_RCVTIMEO`), UDP with an echo server (`sendto`/`recvfrom`, `connect`,
  `poll`, `MSG_PEEK`, a datagram cut short, a datagram from the host to a
  bound port and the answer), TCP (`ECONNREFUSED`, `getaddrinfo` then
  `connect`, 64KB echoed with `MSG_WAITALL`, `select` for reading and
  writing, `fdopen` with `fgets`, `shutdown`, then `bind`/`listen`/`select`
  on the listener/`accept` and an echo for a host client). `socktest local`
  runs only the checks without the network.
- **A real program:** a small portable C program built unchanged with the
  toolchain (an echo server and a netcat-like client, written for Linux),
  talking to the host: that the headers and behaviour fit code that wasn't
  written for QOS.

## Checked against a real library: Jumpropes

Jumpropes (crosscables, github.com/partouf/crosscables; its socket layer,
about 3,000 lines, TCP only) was read against this design to see what real
portable code needs. With the additions above (IPv6 declared,
`gethostbyname`/`hostent`, `getnameinfo`, `gethostname` and the host's own
name resolving, `MSG_NOSIGNAL`) everything it calls on Linux is covered:
`socket`/`bind`/`listen`/`accept`/`connect` on `SOCK_STREAM`,
`setsockopt(SO_REUSEADDR)`, `fcntl` toggling `O_NONBLOCK` around a blocking
`connect` and `listen`, `select` with a zero timeout to test readability and
writability, `recv`, `send(..., MSG_NOSIGNAL)`, `getsockname`/`getpeername`
into a `sockaddr_storage`, `close`, `getaddrinfo` (`AF_UNSPEC`,
`AI_NUMERICHOST`), `inet_pton`/`inet_ntop`/ `inet_ntoa`. It needs TCP (the TCP
plan's stream sockets) and threads (`pthread`, through its base library
Groundfloor), which are outside this design.

**Ported since** (`ports/crosscables.sh`, `Docs/Build.md`): with TCP and
libpthread in place, Groundfloor, Jumpropes and Jumpknots build with a
short patch (QOS as a POSIX system to Groundfloor; `<ifaddrs.h>` and
`<linux/if_link.h>`, never used, left out; Jumpknots on a file-descriptor
BIO, as QOS's OpenSSL has no socket code) and two additions to libposix,
`getservbyname`/`getservbyport` and `usleep`. `data/test/cctest` fetches a
page from the host with Jumpropes' HTTP client, which runs two threads of
its own.

## Steps

1. **Done:** the headers; `addresses.cpp` and the resolver (`etc/hosts`,
   `etc/hostname`, `getaddrinfo`, `gethostbyname`, `getnameinfo`) with the
   host test `names`; `udpsend` takes names. DNS with musl's resolver
   (`etc/resolv.conf`), the host test `dns` and `data/test/dnstest`.
2. **Done:** the descriptor table as its own concern, files and the
   standard streams kinds of it (`stdiotest` still passes).
3. **Done:** UDP sockets.
4. **Done:** TCP sockets.
5. **Done:** `poll` and `select`; `data/test/socktest` and the host test
   `sockets`.
6. **Done:** `getifaddrs` and the interfaces' names. Open: the host's own
   addresses for its name.
7. Half close (`netsockets`). **Done:** `poll` on standard input, Jumpropes
   ported.

## Choices worth a second look

- **Linux's constant values** rather than BSD's: most portable code is tested
  against Linux, and nothing outside a program sees them.
- **Lazy sockets** keep `netsockets` typed and simple (a handle is always
  complete); the cost is that a few errors (`EADDRINUSE` for a `bind`) show at
  the first call that makes the handle. A datagram socket's `bind` makes it
  at once; a stream's can't (it isn't known yet whether it will listen or
  connect), so a stream's port taken shows at `listen`.
- **No new kernel concept:** sockets stay `netsockets` handles owned by the
  program (closed when it ends); the descriptor table is the program's own,
  as for files.
