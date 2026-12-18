# A text web browser: ELinks

ELinks 0.20.1.1 runs on QOS as a native program, `data/bin/elinks`: pages
over HTTP and HTTPS (certificates checked), on the screen with links to
follow, or written out with `-dump`. Built 2026-12-18 with the recipe
`ports/elinks.sh` (`./ports.sh --programs elinks`, after `zlib`, `openssl`
and `libstdcxx`), then `tools/make_test_disk.sh`, or onto the E-350 with
`tools/probe.py HOST --put Output/elinks.prt data/bin/elinks --executable`.
Lynx, the other candidate, needs curses first (`Ncurses.md`); not done.
Related: `PosixSockets.md`, `Editor.md` (the same terminal work).

## Using it

- `elinks URL` (or a file: `elinks /data/page.html`), `elinks -dump URL`.
  Keys as ELinks has them: arrows move between links, Enter follows, Left
  goes back, `g` opens a URL, Escape the menu, `q` quits (asks; `y`).
- HTTPS needs a CA bundle where OpenSSL looks, `/etc/ssl/cert.pem`. QOS's
  `etc` can't hold a directory, so `/etc/ssl` is a link to the data partition
  (`Docs/FsLayers.md`, "Links"): a Linux machine's
  `/etc/ssl/certs/ca-certificates.crt` (170KB) as `data/etc/ssl/cert.pem`
  (`mcopy`, `tools/probe.py HOST --put`), then `ln -s /data/etc/ssl /etc/ssl`
  once. Without it every HTTPS page is "SSL error";
  `-eval 'set connection.ssl.cert_verify = 0'` goes without checking.
- Its directory (history, cookies, bookmarks, `elinks.conf`) is
  `/data/elinks`, made at the first start; `ELINKS_CONFDIR` or `-config-dir`
  choose another. Without a data partition it keeps nothing (as with
  `-no-home`).

## How it is built

Meson with QOS's compilers (`i686-qos-gcc`, `i686-qos-g++`, a cross file
the recipe writes; `-lstdc++` for its one C++ file). Off: what needs a
library without a port (IDN, TRE, libcss, gpm, expat, bzip2, brotli, zstd,
lzma, gettext), what starts other programs through `fork` and pipes
(mailcap, CGI), IPv6, SFTP, the mouse.

`ports/elinks/qos.patch`, each part marked `__QOS__` or `OPENSSL_NO_SOCK`:

| What | Why |
|---|---|
| names looked up in the program itself (`NO_ASYNC_LOOKUP`) | ELinks looks them up in a copy made with `fork` that answers through a pipe; on QOS the copy's pipe doesn't lead back (pipes are within one program) |
| TLS over a descriptor BIO (`BIO_new_fd` + `SSL_set_bio`) | QOS's OpenSSL is built `no-sock` (from before QOS had sockets), so `SSL_set_fd` isn't there; the descriptor BIO reads and writes the socket with `read`/`write`, and retries on `EAGAIN` as the socket BIO does |
| `/data/elinks` as its directory | `$HOME` is `/` (`userenv`), so `$HOME/.config/elinks` can't be made; the first try had made `/.config` in QOS's root |
| no `getifaddrs` (only 127.x is local), no pixel size from `TIOCGWINSZ`, no `utime` | QOS has none of these (`struct winsize` has rows and columns only; QOS keeps no times) |

## Checked (2026-12-18, QEMU, a copy of the test disk)

- `elinks -dump /data/t.html`: heading, paragraph, list, the link list.
- `elinks -dump http://example.com` and `https://example.com` (with the CA
  bundle at `/etc/ssl/cert.pem` through the link), `https://www.openssl.org`: names through DNS, TCP, TLS,
  the certificate checked.
- `elinks https://www.openssl.org` on the screen (160x48), Down three times
  and Enter: the linked page (`openssl-mission.org`) loads.
- `q`, `y`: back in `sh`, whose input works as before (the terminal's modes
  restored).
- A second start finds `/data/elinks` (history kept, no welcome dialog).

## What is missing

- **Colours, reverse video and line drawing.** The terminal in `channels`
  swallows `CSI m`, so the selected link isn't highlighted (the status line
  shows its URL) and dialogs are framed in ASCII. `Editor.md`, "What every
  full-screen editor wants from the terminal": the same list.
- **The screen after quitting** isn't cleared (no alternate screen): the
  prompt comes back where ELinks left the cursor.
- **The master instance**: an ELinks started while another runs doesn't
  attach to it (it would over a Unix domain socket); each runs by itself.
- Downloads keep no time, external viewers (mailcap) and `:!`-like actions
  are off.
- Over ssh it should look as on Linux (the client interprets the
  sequences); not tried.
