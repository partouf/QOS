# musl's DNS resolver in QOS

The DNS resolver of `getaddrinfo` and `gethostbyname` in libposix
(`Src/user/compat/posix/names.cpp`, its third source after numeric
addresses and `etc/hosts`; `Docs/PosixSockets.md`, "Names"), taken from
[musl](https://musl.libc.org/) 1.2.5 (MIT, `COPYRIGHT`;
`musl-1.2.5.tar.gz`, SHA-256
`a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4`, as
musl publishes it). Only these files of its `src/network/`:

- `res_mkquery.c`: the query;
- `res_msend.c`: sending it to every nameserver at once, taking the first
  good answer from one of them (UDP; over TCP again if it was truncated);
- `resolvconf.c`: reading `/etc/resolv.conf` (QOS's `etc/resolv.conf`);
- `dns_parse.c`, `dn_expand.c`: reading the answer;
- `lookup_ipliteral.c`: a nameserver's address;
- `lookup.h`: their declarations;
- `lookup_name.c`: only its DNS part (its includes and `is_valid_hostname`,
  lines 1-24; `dns_parse_callback`, `name_from_dns`, `name_from_dns_search`,
  lines 101-232), unchanged, and at its end QOS's entry `__qos_lookup_dns`
  (IPv4 addresses into an array, the checks of musl's `__lookup_name`
  first).

Changed in them, each marked `QOS:`:

- `res_mkquery.c`: the query ID from `getentropy` (QKernel's generator),
  musl's clock-derived ID only if that fails. musl's ID is the clock's
  nanoseconds, guessable where the clock is coarse.
- `resolvconf.c`: nameservers read as IPv4 only (`AF_INET`, not
  `AF_UNSPEC`): QOS has no IPv6 sockets.

`qos/` holds what musl's own build provides: `musl_qos.h`, included before
every file (`-include`), maps musl's internal helpers onto libposix and
picolibc (`fopen`/`fclose`, `close`, `inet_aton`; no thread cancellation;
TCP Fast Open declared, then refused by `setsockopt` so the TCP retry
connects as usual), and `features.h`, `resolv.h`, `stdio_impl.h`,
`syscall.h` stand in for musl's internal headers. `tools/build_lib.sh`
compiles the files as C into `Output/libposix.a` (`MUSL_FLAGS`:
`-std=gnu99 -D_GNU_SOURCE`); `tools/tests/run.sh dns` compiles them with the
host's compiler and sanitizers.
