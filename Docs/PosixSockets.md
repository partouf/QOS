# POSIX sockets for programs

BSD sockets (`socket`, `bind`, `connect`, `send`, `recv`, `poll`,
`getaddrinfo`, ...) for programs, so that portable C and C++ code (ports,
small servers and clients) runs on QOS's network stack. Built (steps 1 to
5 below: names, the descriptor table, UDP and TCP sockets, `poll` and
`select`); the rest is open. It sits where the POSIX file calls are: in
**libposix** (`Src/user/compat/posix/`, `Output/libposix.a`), picolibc's OS layer.
QOS's own socket API stays `netsockets` (`qos/modules/netsockets.h`: typed
handles, `std::expected`); the POSIX layer is a translation on top of it,
never the other way round.

## What programs get

- **Headers** (in `Src/user/compat/posix/include/`, found ahead of picolibc's, as
  `sys/resource.h` is): `<sys/socket.h>`, `<netinet/in.h>`, `<netinet/tcp.h>`,
  `<netdb.h>`, `<ifaddrs.h>` (`struct ifaddrs`, `getifaddrs`/`freeifaddrs`
  over `netdev` and `netstack`'s listings), `<linux/if_link.h>` (empty but
  for what Linux code includes it for: QOS's toolchain defines `__linux`, so
  ported code takes its Linux branches), and `<arpa/inet.h>` (picolibc's, which has only the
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

### One descriptor table, several kinds

`descriptors.cpp` owns the table (3 standard streams plus `FOPEN_MAX`, 35
in all, `qos::limits` `open_files`): it hands out the lowest free number,
keeps `O_NONBLOCK` for every descriptor, and dispatches `read`, `write`,
`close`, `lseek`, `isatty`, `fstat`, `fcntl` (and `poll`'s question) to
the descriptor's kind, a table of function pointers
(`descriptors::Operations`). Each kind keeps its own state, indexed by the
descriptor. Because the table only holds pointers, a program that never
calls `socket` doesn't link the socket code, nor (`--as-needed`) the module
`netsockets`. A program that does names the module itself: `-lnetsockets`
(`target_link_libraries(NAME PRIVATE netsockets)`); QOS's C library
(`-lc`, `Docs/Build.md`) brings only `channels` and `fs`. A port's
configure checks link too (`recv` found or not), so its recipe gives it
to every link: `-DCMAKE_EXE_LINKER_FLAGS=-Wl,--no-as-needed,-lnetsockets,-lrandomness,--as-needed`
(`ports/curl.sh`; given ahead of the objects, `--as-needed` would drop it
before libposix asks for it).

| File | Concern |
|---|---|
| `descriptors.h/.cpp` | the table and the calls that only dispatch |
| `files.h/.cpp` | two kinds: the standard streams (0, 1, 2) and files on `fs`; `open`, `stat`, `unlink`, ... |
| `sockets.cpp` | the socket kind: a socket's state and every socket call, on `netsockets` |
| `socket_addresses.cpp` | `sockaddr_in` and `netsockets::Endpoint` both ways (pure: host-tested) |
| `socket_errors.cpp` | `netsockets`' results to `errno` (pure: host-tested) |
| `readiness.cpp` | `poll` and `select` |
| `addresses.cpp`, `address_text.cpp` | `inet_pton`/`ntop`/... |
| `names.cpp`, `hosts_file.cpp`, `services.cpp` | `getaddrinfo` and friends |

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
  kept, `SO_RCVBUF`/`SO_SNDBUF` kept and reported but not used (the sizes
  are `etc/tcp.conf`'s), `SO_LINGER` accepted, `SO_ERROR`, `SO_TYPE` and
  `SO_ACCEPTCONN` readable; anything else `ENOPROTOOPT`.
- **Names:** `getsockname` from the socket's local endpoint, `getpeername`
  from its remote one (`ENOTCONN` without).
- **`errno`:** `NO_INTERFACE`/`NO_ROUTE` → `ENETUNREACH`, `NO_NEIGHBOUR` →
  `EHOSTUNREACH`, `TOO_BIG` → `EMSGSIZE`, `DEVICE_REFUSED` → `ENOBUFS`, a port
  taken → `EADDRINUSE`, an address not this host's → `EADDRNOTAVAIL`; for
  streams refused → `ECONNREFUSED`, reset → `ECONNRESET`, timed out →
  `ETIMEDOUT`, written after the end → `EPIPE`; a descriptor that isn't a
  socket → `ENOTSOCK`.

### `poll` and `select`

Each kind answers "ready now?" without waiting
(`descriptors::Operations::readiness`); `poll` asks every descriptor and,
if none is ready, asks again until one is or the time is up, resting 200
µs between rounds (the system call `YIELD` with a time: the core naps, or
on a shared core the other programs run, `Docs/Cooperative.md`; it spun
before, taking the whole core); every round's zero-timeout `netsockets`
calls also do the network stack's work. `socktest` passes on a core of its
own and on a shared one (with `Sharing::ALLOWED` and `SMP=2`). For a socket the question is a call with
timeout 0: a datagram, stream bytes (up to 4KB), the end of the stream or a
connection a listener accepted, taken in that way, are kept with the socket
for the call that wants them (`MSG_PEEK` uses the same store). A connected
stream is writable unless `SHUT_WR`; a reset shows as `POLLERR`/`POLLHUP`
and `SO_ERROR`. `select` is `poll` over its sets (`FD_SETSIZE` 64; an error
or the end counts as readable; nothing is ever exceptional). Files are
always ready; so is standard input, which can't yet say whether a read
would wait (that needs a `channels` export: see below).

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
2. **A loopback device** in `netstack` (127.0.0.1 between programs).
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
   host test `names`; `udpsend` takes names.
2. **Done:** the descriptor table as its own concern, files and the
   standard streams kinds of it (`stdiotest` still passes).
3. **Done:** UDP sockets.
4. **Done:** TCP sockets.
5. **Done:** `poll` and `select`; `data/test/socktest` and the host test
   `sockets`.
6. The host's own addresses for its name, `getifaddrs` (`netstack`'s
   `interface` and `address`, already open to programs); the loopback
   device.
7. Half close (`netsockets`) and `poll` on standard input (`channels`); a
   real program ported (Jumpropes: it needs `pthread` besides).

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
