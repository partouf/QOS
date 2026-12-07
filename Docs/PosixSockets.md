# POSIX sockets for programs: the design

BSD sockets (`socket`, `bind`, `connect`, `send`, `recv`, `poll`,
`getaddrinfo`, ...) for programs, so that portable C and C++ code (ports,
small servers and clients) runs on QOS's network stack. A design: nothing of
it exists yet. It sits where the POSIX file calls already are: in
**libposix** (`Src/user/posix/`, `Output/libposix.a`), picolibc's OS layer.
QOS's own socket API stays `netsockets` (`qos/modules/netsockets.h`: typed
handles, `std::expected`); the POSIX layer is a translation on top of it,
never the other way round.

## What programs get

- **Headers** (in `Src/user/include/`, found ahead of picolibc's, as
  `sys/resource.h` is): `<sys/socket.h>`, `<netinet/in.h>`, `<netinet/tcp.h>`,
  `<netdb.h>`, `<ifaddrs.h>` (`struct ifaddrs`, `getifaddrs`/`freeifaddrs`
  over `netdev` and `netstack`'s listings), `<linux/if_link.h>` (empty but
  for what Linux code includes it for: QOS's toolchain defines `__linux`, so
  ported code takes its Linux branches), and `<arpa/inet.h>` (picolibc's, which has only the
  byte-order macros, through `#include_next`, plus `inet_pton`, `inet_ntop`,
  `inet_addr`, `inet_aton`, `inet_ntoa`). Types and constants with Linux's
  values (`AF_INET` 2, `SOCK_STREAM` 1, `SOCK_DGRAM` 2, `sockaddr_in` with
  port and address in network order), so ported code needs no changes.
  `<poll.h>` and `<sys/select.h>` are picolibc's (declared there, implemented
  nowhere yet: libposix implements them).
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
- **IPv6: declared, not supported.** Code that handles both families must
  compile, so the headers have IPv6's types and constants (`AF_INET6`,
  `struct in6_addr`, `struct sockaddr_in6`, `IN6ADDR_ANY_INIT`,
  `in6addr_any`, `struct sockaddr_storage`, `INET6_ADDRSTRLEN`) with Linux's
  layouts; at run time `socket(AF_INET6, ...)` fails with `EAFNOSUPPORT`,
  `getaddrinfo` returns only IPv4 for `AF_UNSPEC` and `EAI_FAMILY` for
  `AF_INET6`, and `inet_pton`/`inet_ntop` do handle the IPv6 text form
  (pure code, and programs format addresses with them).
- **Left out at first:** `AF_UNIX`, raw sockets, `sendmsg`/
  `recvmsg` and their control data, `SO_LINGER`, out-of-band data, signals
  (`SIGPIPE`: a write to a closed connection fails with `EPIPE`, as with
  `MSG_NOSIGNAL`), DNS (names from `etc/hosts`; a resolver library later).

## The design

### One descriptor table, two kinds

Today `files.cpp` owns the descriptor table (3 standard streams plus
`FOPEN_MAX` files, 35 in all, `qos::limits` `open_files`). It becomes its own
concern, and files and sockets are two kinds in it:

| File | Concern |
|---|---|
| `descriptors.h/.cpp` | the table: allocating the lowest free number, a descriptor's kind (file or socket), `close` dispatching by kind, `fcntl`'s flags (`O_NONBLOCK`) for both |
| `files.cpp` | what it does now, on the file kind |
| `sockets.cpp` | the socket calls, on the socket kind |
| `socket_state.h/.cpp` | one socket's state and its translation to `netsockets` (below) |
| `addresses.cpp` | `inet_pton`/`ntop`/..., `sockaddr_in` and `netsockets::Endpoint` both ways (pure: host-tested) |
| `names.cpp` | `getaddrinfo` and friends: numeric hosts, `localhost`, `etc/hosts` |
| `readiness.cpp` | `poll` and `select` |
| `errors.cpp` | `netsockets`' results to `errno` |

A descriptor is a `std::variant<FileState, SocketState>` (programs are
hosted; the table stays a fixed array, no heap). `read`, `write` and `close`
dispatch on the kind, so `read(fd)` on a socket is `recv(fd, ..., 0)`.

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
| UDP open | `sendto()` or `recvfrom()` on an unconnected socket, or `bind()` followed by either | `open_server(local)` (any port if 0: see "netsockets changes") |
| UDP connected | `connect()` on a datagram socket | `open_client(remote, local)`; `connect` again replaces it |
| listening | `listen()` | `listen(local, backlog)` |
| connected stream | `connect()` on a stream socket, or `accept()` | `connect(...)`, or the `Stream` `accept` returned |

### The calls, mapped

- **Datagrams:** `sendto` → `send_to`, `send` on a connected one → `send`,
  `recvfrom`/`recv` → `receive` (the source into the `sockaddr`); a
  datagram longer than the buffer is truncated (`MSG_TRUNC` reports its
  size, as Linux).
- **Streams:** `send`/`write` → `write` (returns what was taken; a full
  buffer blocks, or `EAGAIN` with `O_NONBLOCK`), `recv`/`read` → `read`
  (0 once the peer closed), `shutdown(SHUT_WR)` → the stream's FIN
  (`close_stream` closes; a half close needs `netsockets::shutdown`: see
  below), `shutdown(SHUT_RD)` only marks the descriptor.
- **Blocking:** every blocking call passes a timeout down: `O_NONBLOCK` is 0
  (`EAGAIN`/`EWOULDBLOCK` when nothing is there), `SO_RCVTIMEO`/
  `SO_SNDTIMEO` their value, else "for good" (a loop of long waits). A
  non-blocking `connect` returns `EINPROGRESS` and completes in `poll`
  (needs the asynchronous connect below); until then `connect` always blocks.
- **Options:** `SO_REUSEADDR` and `SO_BROADCAST` accepted (no effect yet),
  `TCP_NODELAY` accepted (Nagle is off anyway), `SO_RCVTIMEO`/`SO_SNDTIMEO`
  kept, `SO_RCVBUF`/`SO_SNDBUF` passed to the stream's buffer sizes when it
  is made (`etc/tcp.conf`'s limits), `SO_ERROR`, `SO_TYPE` and
  `SO_ACCEPTCONN` readable; anything else `ENOPROTOOPT`.
- **Names:** `getsockname` from the socket's local endpoint (the port the
  stack chose: see below), `getpeername` from its remote one (`ENOTCONN`
  without).
- **`errno`:** `NO_INTERFACE`/`NO_ROUTE` → `ENETUNREACH`, `NO_NEIGHBOUR` →
  `EHOSTUNREACH`, `TOO_BIG` → `EMSGSIZE`, `DEVICE_REFUSED` → `ENOBUFS`, a port
  taken → `EADDRINUSE`, an address not this host's → `EADDRNOTAVAIL`; for
  streams refused → `ECONNREFUSED`, reset → `ECONNRESET`, timed out →
  `ETIMEDOUT`, written after the end → `EPIPE`; a descriptor that isn't a
  socket → `ENOTSOCK`.

### `poll` and `select`

A program waiting on several sockets (and the terminal) at once needs one
call that waits for any of them; waiting on each in turn would block on the
first. So `netsockets` gets a readiness call (below) that takes a list of
handles and what to wait for, runs the stack's `step()` (the TCP plan's
polling function) and returns which are ready: a datagram queued, stream
bytes or the end, a finished handshake for a listener, room to write, an
error. `poll` maps its `pollfd`s onto it; `select` is `poll` over its sets
(`FD_SETSIZE` 64, beyond the descriptor table anyway). Files are always
ready. Standard input (fd 0) is ready when its channel has a whole typed
line: that needs a small `channels` export saying whether a read would
return at once.

### Names: `getaddrinfo`

`gethostname` gives the host's name from `etc/hostname` (one line;
`qos` without the file). Looking that name up (`getaddrinfo` or
`gethostbyname`) gives every address of every interface (`netstack`'s
listing), as portable code that lists "this machine's addresses" expects
(Jumpropes' `ListNetworkInterfaces` does exactly that).

There is no DNS yet. Names are resolved by a list of sources, tried in
order, each a function of its own; DNS will be one more entry at the end,
and no caller changes:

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
3. **the host's own name** (`gethostname`, above): every address of every
   interface.

`getaddrinfo` (one result per address and socket type asked for; the service
numeric or one of a few well-known names, `telnet`, `syslog`, `echo`;
`AI_PASSIVE` gives 0.0.0.0), `gethostbyname` (a static `hostent`, as POSIX
has it) and `getnameinfo` (an address back to its first name in
`etc/hosts`, else numeric; `NI_NUMERICHOST` always numeric) are built on the
list. The `etc/hosts` reader is pure (text in, entries out) and
host-tested. Only `AF_INET`.

This part needs no sockets at all: the headers, the address conversions and
the resolver can come first, and a program can resolve a name and hand the
address to `netsockets` (`udpsend` and `logger` could then take names).

`localhost` needs **127.0.0.1 to work**: `netstack` has no loopback
interface yet. Either a loopback interface (a `NetworkDevice` that hands
its frames back, registered in `netdev` as `loopback 0` and configured
`127.0.0.1/8` in `etc/network.conf`), or `localhost` resolving to the first
interface's address until then. The loopback device is the clean answer and
small.

## What it needs from the modules

From `netsockets` (beside what the TCP plan's step 5 adds: `listen`,
`accept`, `connect`, `write`, `read`, `close_stream`):

1. **A datagram socket on a free port** that sends anywhere: `open_server`
   with port 0 (today a server needs a port), for an unconnected UDP socket
   that only ever sends.
2. **A socket's local endpoint** (`local_endpoint(socket)`): the port the
   stack chose, for `getsockname` (a stream's too).
3. **Readiness** (`wait_ready(list, timeout)`, one call for many handles),
   for `poll` and `select`.
4. **Half close** of a stream (`shutdown`: FIN, reading goes on), and an
   **asynchronous connect** (a stream that is "connecting" and becomes ready
   for writing when the handshake is done) for non-blocking `connect`.
5. **Per-socket sizes and timeouts** at creation (the TCP plan already lets
   `tcp_connect`/`tcp_listen` take buffer sizes).

From `channels`: whether a channel's `read` would return at once (stdin in
`poll`). From `netstack`: the loopback device (above).

Each of these is a typed `netsockets` call first; the POSIX layer only
translates.

## Testing

- **Host tests** (`tools/tests/`, as the TCP plan puts them): `inet_pton`/
  `inet_ntop` against Linux's answers for the same strings (also the
  malformed ones), `sockaddr_in` ↔ endpoint, the `getaddrinfo` parts that
  are pure (numeric hosts, services, `etc/hosts` text), the `errno` table.
- **`bin/socktest`** (as `bin/stdiotest` for stdio): numbered checks in
  QEMU against host helpers through `hostfwd`: UDP `sendto`/`recvfrom` with
  an echo server, `connect`ed UDP, `getsockname` after an ephemeral bind,
  TCP `connect`/`send`/`recv` and `listen`/`accept`, `shutdown(SHUT_WR)`
  and the peer's end, `O_NONBLOCK` (`EAGAIN`), `SO_RCVTIMEO`, `poll` over a
  listener, a stream and stdin, `select`, `fdopen` with `fgets` on a
  stream, every `errno` reachable (refused, unreachable, address in use,
  not a socket).
- **A real program:** a small portable C program built unchanged with the
  toolchain (an echo server and a netcat-like client, written for Linux),
  talking to the host: that the headers and behaviour fit code that wasn't
  written for QOS.

## Checked against a real library: Jumpropes

Jumpropes (crosscables, github.com/partouf/crosscables; its socket layer,
about 3,000 lines, TCP only) was read against this design to see what real
portable code needs. With the additions above (IPv6 declared, `<ifaddrs.h>`,
`<linux/if_link.h>`, `gethostbyname`/`hostent`, `getnameinfo`,
`gethostname` and the host's own name resolving, `MSG_NOSIGNAL`) everything
it calls on Linux is covered: `socket`/`bind`/`listen`/`accept`/`connect`
on `SOCK_STREAM`, `setsockopt(SO_REUSEADDR)`, `fcntl` toggling `O_NONBLOCK`
around a blocking `connect` and `listen`, `select` with a zero timeout to
test readability and writability, `recv`, `send(..., MSG_NOSIGNAL)`,
`getsockname`/`getpeername` into a `sockaddr_storage`, `close`,
`getaddrinfo` (`AF_UNSPEC`, `AI_NUMERICHOST`), `inet_pton`/`inet_ntop`/
`inet_ntoa`. It needs TCP (the TCP plan's stream sockets) and threads
(`pthread`, through its base library Groundfloor), which are outside this
design.

## Steps

1. **Done:** the headers (types and constants; the socket calls come with
   step 3); `addresses.cpp` and the resolver (`etc/hosts`, `etc/hostname`,
   `getaddrinfo`, `gethostbyname`, `getnameinfo`) with the host test
   `names`; `udpsend` takes names.
2. The descriptor table as its own concern, files moved onto it (stdio's
   tests still pass).
3. UDP sockets (needs `netsockets` 1 and 2); `bin/socktest`'s UDP part.
4. TCP sockets (after the TCP plan's step 5); its TCP part.
5. `poll` and `select` (needs `netsockets` 3 and the `channels` export).
6. The host's own addresses for its name, `getifaddrs`; the loopback device.
7. Non-blocking `connect` and half close (`netsockets` 4); a real program
   ported.

## Choices worth a second look

- **Linux's constant values** rather than BSD's: most portable code is tested
  against Linux, and nothing outside a program sees them.
- **Lazy sockets** keep `netsockets` typed and simple (a handle is always
  complete); the cost is that a few errors (`EADDRINUSE` for a `bind`) show at
  the first call that makes the handle, unless `bind` makes it at once,
  which it should for streams being listened on and for UDP: so `bind` does
  make the handle where it can, and laziness remains only between `socket`
  and the call that says what the socket is.
- **No new kernel concept:** sockets stay `netsockets` handles owned by the
  program (closed when it ends); the descriptor table is the program's own,
  as for files.
