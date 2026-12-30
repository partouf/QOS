# A Wayland server for QOS

Plan and a first server (2026-12-19). A Wayland compositor that runs on QOS itself,
written against QOS's own interfaces (modules, events, the runtime), not
libposix. What Wayland is and its minimal feature set:
`/opt/git/wayland/WAYLAND_SERVER_OVERVIEW.md`. Related: `Compositor.md` (the
placement of several pictures; part 4 c is this route), `Graphics.md`,
`LinuxGraphics.md`, `LinuxPrograms.md`, `PosixSockets.md`.

## Decided (2026-12-19)

- **The server is a daemon**: a ring 3 program, `sbin/wayland`,
  started by `startup` like `nettermd` and `sshd`, on a terminal of its own.
  Its `display` picture is the desktop of that terminal's page
  (`Compositor.md` 3 ii). A module only if a program turns out impossible.
  Why: what clients send is untrusted, and parsing it in ring 3 ends no core
  when it goes wrong.
- **The transport is `netsockets`**: Wayland's byte stream over a TCP stream,
  the server waiting on all its clients and its listener with
  `netsockets::wait`. Replaced (2026-12-19) by `fs`'s local sockets, with
  handles beside the bytes ("The transport" below).
- **Buffers (`wl_shm`) go through the stream, or through a module in
  between**; a new kind of page or frame shared between programs only if
  neither works.
- **No pointer at first**: `wl_seat` with a keyboard only.

## Built: the protocol code (2026-12-19)

In `Src/user/wayland/protocol/`, plain C++ for both sides (the server, and
later a native client), nothing from QOS or POSIX:

- `wire.h`/`wire.cpp`: the wire format. `first_message` cuts a message off
  the bytes received (or says it isn't all there yet); `decode` checks a body
  against the message's `MessageSpec` (sizes, strings ending with their NUL,
  null only where the protocol allows it, a NEW_ID never 0) and fills
  `Argument`s, taking file descriptors as `Handle`s in order from a list
  beside the bytes; `MessageWriter` writes one, and takes it out again if it
  can't be sent (over `MOST_MESSAGE_BYTES`, a NUL inside a string). The
  handles travel beside the bytes, as `fs::Passed` ("The transport" below).
- `tools/wayland_protocol.py` (choice 5 a, generated) turns
  `third_party/wayland/wayland.xml` (Wayland 1.22.0) and `xdg-shell.xml`
  (wayland-protocols 1.45) into `protocol.h`/`protocol.cpp` at build time,
  namespace `wayland::protocol::INTERFACE`: the enums, `interface` (the
  tables), `requests::NAME`/`events::NAME` that write a message, and
  `RequestHandler`/`EventHandler` with a pure virtual function per message,
  called with typed arguments. `MOST_ARGUMENTS` (8) sizes the `Argument`s.
- Host tests (`tools/tests/run.sh`): `wayland`, messages worked out by hand
  from the wire format; `wayland_libwayland` (named only, it needs
  libwayland-dev), the build machine's libwayland-client on the other end of
  a socketpair: what it sends decoded, what the generated senders write
  reaching its listeners, a pool's and a keymap's file descriptors included.

## Built: a draft of the server (2026-12-19)

The daemon, `sbin/wayland [SECONDS]` (`DAEMON_PROGRAMS`; without SECONDS
it doesn't end), `Src/user/wayland/`; `startup` starts it at boot on
terminal 3 (Alt+F4), where its desktop is (since 2026-12-20; before, it was
`data/bin/wayland`, started by hand):

- **The core**, `server/`, plain C++ (no QOS, no POSIX), around three seams
  (`seams.h`): `Screen` (put a row of pixels, present), `Handles` (a pool's
  memory behind a handle, a handle for bytes such as the keymap) and the
  caller handing each client's bytes and handles to `Client::receive` and
  sending `Client::output()`. So the transport and where pool memory lives
  (choices 2 to 4) stay outside.
  - `client.cpp`: a client's objects (a sorted vector by id: programs have no
    `std::map`); every message checked before a handler sees it (the object,
    the opcode and its `since`, the arguments, new ids free and in the
    client's range, objects named existing and of the right interface);
    `wl_display.error` and `delete_id`; objects that remove themselves go
    after their message.
  - `server.cpp`: the globals (`wl_compositor` 6, `wl_shm` 1, `xdg_wm_base`
    5, `wl_output` 4, `wl_seat` 7), windows placed side by side
    (`placement.cpp`, a stand-in for `Compositor.md`'s rule), each window's
    changed rows put on the screen in one picture per `compose`, then the
    frame callbacks with the time; keyboard focus on the newest window.
  - `core.cpp` (`wl_display`, `wl_registry`, `wl_callback`), `compositor.cpp`
    (`wl_surface` with pending and current state; at commit the damaged rows
    are copied out of the buffer and the buffer released at once; scale 1 and
    the normal transform only), `shm.cpp` (ARGB8888 and XRGB8888, pools,
    buffers, the checks of offset and stride), `xdg_shell.cpp` (configure
    after the first commit, a buffer only after `ack_configure`, tiled and
    activated states, no window-manager capabilities; popups dismissed at
    once), `output_seat.cpp` (the screen's mode; a seat with a keyboard: a
    keymap if there is one, repeat by the client; inert pointer and touch),
    `keys.cpp` (QOS's keys to Linux's codes, `bin/linux`'s table; QOS's own
    repeats dropped).
- **The daemon**, `wayland.cpp` and `display_screen.cpp`: the screen is its
  `display` picture (rows written where they go, `show()` per picture), keys
  from the keyboard topic for its own terminal, the keymap from
  `/data/share/wayland/keymap.xkb` if it is there (`third_party/xkb`, US, put
  there by `tools/make_test_disk.sh`: `DATA_SHARE`), the loop
  (`connections.cpp`: sleeps in `fs::wait_sockets` until the listener, a client's
  stream or the mailbox has something, takes in what came, then the keys from the
  mailbox, `compose`, and sends out what each client has, the rest when
  there is room).
- **The transport** (2026-12-19): `fs`'s local sockets (`FsLayers.md`,
  "Local sockets"), the listener `wayland-0`; every program may connect
  (`fs::Accepted` says which program and clearance, for a rule later). What
  Linux passes as file descriptors rides beside the bytes (`fs::Passed`,
  `fs::send`/`fs::receive` with a list of them): each thing that comes
  becomes a `wire::Handle` of that client's (`PassedHandles`), taken by the
  message that names it; a stream or listener no message takes is closed.
  What goes out rides on the first byte of the client's output it came
  with, so it arrives with or before its message. More than 28 things at one
  place (libwayland's most per `sendmsg`) ends the client: the rest were
  let go.
- **Pools and the keymap** (2026-12-19), `shared_memory.cpp`, on
  `SharedMemory.md`'s tokens: a client's `wl_shm.create_pool` comes with
  {memory, a token, its pages}; the server maps that block whole, read-only,
  at an address of its own (after its image, below 0x10000000), and reads a
  buffer's rows from it at commit (as before, into its own copy, then
  release). `wl_shm_pool.resize` after the client grew its block: the larger
  block is mapped somewhere new, then the old mapping goes; a resize within
  the block's pages maps nothing. The mapping goes with the pool's last
  buffer. The keymap is copied once into a block of the server's; each
  `wl_keyboard` gets a read-only token of its own for it (`derive_token`).
- **Tests:** the host test `wayland_server` (named only, needs libwayland-dev
  and wayland-scanner): libwayland-client programs with xdg-shell on
  socketpairs against the core, a screen in memory; a window configured to the
  whole screen, its pixels and the background beside it, release, the frame
  callback's time, a key pressed (QOS's repeat dropped) and released, a second
  window: both reconfigured side by side, focus moved, the first gone and the
  second widened; a buffer before the configure was acknowledged ends the
  client with xdg_surface's error. In QEMU (2026-12-19): `data/bin/wayland 3`
  from `sh` covers its terminal with the background, `wayland 1` ends with 0
  and the terminal's text comes back. `data/test/waytest`, a client on the
  same protocol code (no libwayland, no POSIX), starts the server, connects
  and checks the globals, the output being the screen, its window configured
  to the whole screen and acknowledged, a picture from a pool of shared
  memory (its token passed with `create_pool`) released and its frame done,
  the pool grown (block, then `resize`) and a picture from the new part
  shown (seen on a headless screenshot), the keymap mapped from its token
  (with a keymap on the test disk; without, that none comes), and an
  unknown object answered with wl_display's error and the end: all pass, in
  32-bit and 64-bit.
- **A Linux client** (2026-12-20): libwayland-client finds the server with
  `XDG_RUNTIME_DIR=/run` and `WAYLAND_DISPLAY=wayland-0` (`bin/linux`'s
  `AF_UNIX` and `SCM_RIGHTS` on `fs`'s local sockets, `PosixSockets.md`).
  `data/test/linux_wayland` (`Src/user/linux/tests/wayland.c`, the build
  machine's libwayland-client, dynamic; `tools/make_test_disk.sh` builds it
  for the 64-bit test disk when libwayland-dev and wayland-scanner are there,
  and puts its loader and libraries into `linux/`): a window, a picture from
  a memfd pool, the keymap mapped from its descriptor. `waytest` runs it
  after its own checks, then ends the server. All pass in 64-bit (rerun
  2026-12-20).
- **`weston-simple-shm`** (2026-12-20, 64-bit, QEMU): Weston 14.0.1's
  `clients/simple-shm.c` alone, built against the build machine's
  libwayland-client with a Linux build's configuration
  (`Output/ports/weston/build.sh`, not in the tree), runs through
  `bin/linux` and draws its window over the whole screen, animated. It
  needed `fallocate` in `bin/linux` (Weston's `os_create_anonymous_file`
  calls `posix_fallocate` on its memfd). First started through `probed`
  (`Output/ports/weston/drive.sh`); since the server runs from boot and
  every environment group starts with `XDG_RUNTIME_DIR=/run` and
  `WAYLAND_DISPLAY=wayland-0` (`userenv`, as a Linux login session sets
  the first), typed into the shell: its window is on Alt+F4. `waytest`
  uses the server that runs (it starts and ends one only when none does).
- Not yet: `foot`, pings (`xdg_wm_base.ping`), `wl_subcompositor`,
  `wl_data_device_manager`, `zxdg_decoration_manager_v1`, popups (dismissed
  at once), scale and transforms other than 1 and normal, a pointer; not
  tried on the E-350.

## What Wayland asks for, and what QOS has

| Wayland needs | Linux gives it with | QOS |
|---|---|---|
| a two-way byte stream per client, found by name | a UNIX socket at `$XDG_RUNTIME_DIR/wayland-0` | `fs`'s local sockets, `/run/wayland-0`; `AF_UNIX` in libposix and `bin/linux` (since 2026-12-19) |
| passing a pool, a keymap along with a message | `SCM_RIGHTS` (file descriptors) | `fs::Passed` beside the bytes of a local socket (since 2026-12-19) |
| memory the client draws in and the server reads (`wl_shm_pool`) | `memfd` + `mmap(MAP_SHARED)` in both | blocks of shared memory with tokens (`SharedMemory.md`, since 2026-12-19); `bin/linux`'s `memfd_create` and `MAP_SHARED` of it |
| the screen | DRM/KMS | the module `display`: one full-screen picture per program, copied in (`display::write`, at most 256KB per call), shown while that program's terminal is on the screen |
| keys | evdev / libinput, an XKB keymap | the keyboard topic (`qos/modules/keyboard.h`): HID usages, modifiers, repeats |
| one loop waiting on everything | `epoll` | `fs::wait_sockets`, for the sockets and the keys' events (`sockets::Kind::EVENTS`) |
| clients | libwayland-client | Linux programs through `bin/linux` (libwayland-client works, `linux_wayland`); native ones on our own client side (`waytest`'s) |

## Open choices

Status (2026-12-19): 1 was answered by `fs`'s local sockets instead. 3 and
4 by shared memory with tokens passed beside the bytes (`SharedMemory.md`,
whose narrowed points the user confirmed; the server is built on them,
above), not by the options listed here, which stay as they were weighed. 2
by neither option: `AF_UNIX` in `bin/linux` on `fs`'s local sockets, so
libwayland-client connects to the path as on Linux (2026-12-20).

### 1. Loopback

Built since as a (2026-12-20, `Src/modules/netstack/link/loopback.cpp`, `loopback 0
127.0.0.1/8` in `etc/network.conf`), for other programs: the server doesn't use it.
Before, `netstack` had none: interfaces came only from
the card drivers, and a frame to the own address went out to the card.
Whatever carries the frames, `netsockets::wait` wakes on a change of the
connection (`waiters::changed`), so either way below needs nothing more there.

| | how | cost |
|---|---|---|
| a. **A loopback device** | a `NetworkDevice` in `netdev` (`loopback 0`) that hands its frames straight back, `127.0.0.1/8` in `etc/network.conf` | small; the general answer (`localhost` for every program, curl's `socketpair` fallback); it has no interrupt, so it counts as polled: waits end after short rests (200 us at first) and step the stack themselves; a large MTU (64KB) for pixels |
| b. **Own addresses recognised when sending** | `netstack` delivers a frame for one of its own addresses to itself instead of to the card | no new device, but 127.0.0.1 still not there; the same polling |

### 2. Reaching the server from a Linux client

libwayland-client connects to `$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY`, an
`AF_UNIX` path, which `bin/linux` refused then.

- a. **`WAYLAND_SOCKET`**: libwayland-client takes an already connected fd
  from this variable. A launcher (or `bin/linux` itself, given an option)
  connects to the server and starts the program with the socket's number.
  No `AF_UNIX` at all.
- b. **`AF_UNIX` mapped onto TCP** in `bin/linux`: a connect to the path
  becomes a connect to `127.0.0.1:PORT` (a table of paths and ports, e.g. in
  `etc/`). Any program finds the server as on Linux.

### 3. File descriptors

Wayland sends fds out of band (`wl_shm.create_pool`'s pool,
`wl_keyboard.keymap`'s keymap). TCP has no control data. Options:

- a. **An envelope** around everything on the connection: records of
  "Wayland bytes", "a pool, its id and size", "pixels", "a request for
  pixels". The client's side (`bin/linux`'s `sendmsg`/`recvmsg` on a
  Wayland connection, or the native client library) wraps and unwraps;
  an fd becomes a pool id on the way.
- b. **A second connection** per client for everything that isn't Wayland
  bytes; the Wayland connection stays plain Wayland (readable on the wire).
  The server, reading a message with an `fd` argument, takes the next record
  from the second connection (in order there, as fds are in Wayland).

### 4. The pixels

Shared memory between programs, the case "only if neither works" of the
decision above, is being designed in `SharedMemory.md` (options; what this
server needs from it: "Its users"; handing a token over a local socket:
choice 8).

The client draws in its own memory (`bin/linux`: a `memfd` mapped writable,
private to the client). The server needs the pixels of the attached buffer
at `commit`, before it releases the buffer.

| | how | cost |
|---|---|---|
| a. **Pulled by the server, in the stream** | at `commit` the server asks the client's side for the damaged rectangle of the buffer; `bin/linux` answers in its receive path (the client waits for its frame callback there anyway), copying from the `memfd`; then the server releases the buffer | no Wayland knowledge in `bin/linux`, only the framing; only the damage travels; a client blocked elsewhere delays its own frame only |
| b. **Pushed at every send** | before each send on the Wayland connection, `bin/linux` sends every pool, whole | simplest, no request back; a whole pool per message (a 4MB pool many times a frame) |
| c. **A module in between** | pools live in a module; the client's side copies in at a send (as b), the server copies out the damaged rectangle | no pixels through TCP; pools on the kernel heap (32MB, shared with everything); still a copy in without knowing what changed, unless combined with a |

The server keeps a copy of each surface's current content in its own memory
anyway (a released buffer may be drawn into again), so it never depends on
the client's pages after release.

Native QOS clients use the same framing through a small client library on
QOS's runtime; their pools are their own memory.

### 5. The protocol code

- a. **Generated** from `wayland.xml` and `xdg-shell.xml` by a script in
  `tools/` at build time: C++ opcodes, argument signatures and a typed
  dispatch per interface (what `wayland-scanner` does for C).
- b. **Written by hand** per interface.

Either way the wire codec (header; `int`/`uint`/`fixed`/`string`/`array`/
`object`/`new_id`) and the framing of 3 are pure code with host tests in
`tools/tests`.

### 6. Clients first

A native test client (`data/test/waytest`: one window, a pattern, checked by a
headless screenshot); then `weston-simple-shm` (static, through `bin/linux`);
then `foot` (dynamic, its libraries in `/data/linux`); GTK later. 32-bit,
64-bit (the E-350) or both.

## The framebuffer as it is (investigated 2026-12-19)

From the card to the program (`qos/modules/channels.h`, `qos/modules/display.h`,
`Src/modules/display/pictures.cpp`, `Src/modules/channels/canvas.cpp`,
`Src/user/linux/framebuffer.cpp`, `Radeon.md`):

- **The card.** `startup` reads `etc/display.conf` (`terminals picture`,
  `size 1280 768`, `vsync on`) and asks `radeon` (the E-350: the mode the
  BIOS left, 1280x768, 32 bits, sent out as 1280x720 at 50 Hz; no mode can be
  set) or else `bochsvga` (QEMU: any size) to give `channels` a picture
  (`channels::Picture`: pixels, width, height, pitch). Both give a second,
  hidden one of the same size and a `flip` that shows it from the card's next
  frame on. Mapped write-combining (PAT): the processor writes it at about
  2,500 MB/s on the E-350; reading it back is very slow. One pixel format:
  32 bits, `0x00RRGGBB`. Without such a card: VGA text, and no pictures at all
  (`display::info` false).
- **The terminals** are drawn into that picture by `channels` (only the cells
  that changed). Alt+F1..F8 shows one of the 8 terminals (`TERMINALS`).
- **A program's picture** (`display`): the first `display::write` makes one,
  black, as large as the screen, on the kernel's heap (1280x768 is 3.75MB; the
  heap is 32MB in the 32-bit image, about 1GB in the 64-bit one; at most 4 pictures), tied to the terminal of the program's output; it
  covers that terminal's text (`channels::cover`). One per terminal, one per
  program; it goes when the program ends.
  - `display::write(offset, pixels)` copies at most 256KB per call (module
    calls run with interrupts off) and notes the changed rows (one range,
    `first_changed`..`end_changed`, whole rows).
  - Without `show()` the boot processor's loop (`uptime::in_background`)
    copies the changed rows straight to the screen, in strips of 16 rows,
    whenever it comes round: tearing possible.
  - With `display::show()` (a program that calls it once is from then on only
    shown so): the changed rows, plus those the hidden picture still lacks,
    go into the hidden picture (`channels::draw_hidden`) and `flip`; `show`
    first rests (500 us at a time, at most 100 ms) while the previous flip
    hasn't happened (`is_flipping`), so at most one picture per frame of the
    screen (50 Hz on the E-350). It returns when the copy is done and the flip
    asked for, not when it is on the screen. No event says a frame passed.
  - `display::timings` measures the copies and waits.
  - Only while its terminal is the one shown; switched back to, the whole
    picture is drawn again (the module keeps it).
- **`/dev/fb0`** is the same picture: a file to write (`fs`'s device, the
  same `display::write`), and in `bin/linux` `mmap` gives the program memory
  of its own, two screens high, that `bin/linux` copies to the screen at the
  program's system calls (before a rest of 15 ms or more at once, else at most
  every 15 ms, or 50 ms if unsure), or at
  `FBIOPAN_DISPLAY` with `show()`. The same problem the Wayland buffers have
  (nobody says when memory was written), solved by looking at system calls.

### What it means for the server

- The daemon needs a terminal of its own among the 8 (its output led there by
  `startup`), and its desktop is seen only while that terminal is shown. Keys:
  the keyboard topic's events carry the shown terminal as their key, so the
  server takes those of its own terminal.
- The pixels' way from a client to the screen today: the client's buffer →
  (the transport) → the server's copy of the surface → (`display::write`) the
  module's picture → (`show`) the card's hidden picture → flip. Each copy of a
  full 1280x768 frame is 3.75MB, about 1.5 ms at 2,500 MB/s on the E-350.
- No overlap (`Compositor.md`) means no blending and no stacking order, so
  the server needs no screen-sized buffer of its own: it can `display::write`
  each damaged row of a surface straight to its place (each row of a window
  is one contiguous run of bytes in the picture). Costs a module call per row
  (768 for a full-height window) instead of 15 for a whole screen; the other
  way is a screen-sized buffer in the server and writing changed rows whole.
- The changed rows are one range per picture: two small windows at the top
  and the bottom that change in one frame copy every row in between (whole
  rows, the full width). Fine for one or two windows; a list of ranges in
  `display` if it matters.
- Frame callbacks (`wl_callback.done`) after `show()` returns: that paces
  clients to the screen's rate, at most one frame per screen frame. Their
  time argument from `uptime`.
- `wl_output`: the mode from `display::info` (width, height), the refresh
  rate not known to `display` (50 Hz on the E-350, from `Radeon.md`; QEMU's
  is any), scale 1, no physical size (no EDID read): 0 by 0 is allowed.
- Later, to cut copies: the server's pages shown without `display::write`
  (`Compositor.md` 4 b, shared frames: a kernel choice), or the radeon copy
  engine doing the last copy (it reaches only the card's memory now).

## Keys and placement (no choice needed yet)

- `xdg_toplevel.configure` gives each window its size, so `Compositor.md`'s
  no-overlap placement works as a tiling window manager does. Popups overlap:
  later.
- Keys: the keyboard topic, HID usages turned into evdev codes (a fixed
  table), the modifiers into XKB masks. The keymap is an XKB text file made
  once on the build machine (`xkbcomp`, US: `third_party/xkb`), in
  `data/share/wayland`, sent as shared memory beside the bytes. No xkbcommon in the server. Focus: a key through
  `hotkeys` to the next window.
- `netsockets::wait` doesn't wake on events; the keyboard mailbox is looked at
  after each wait, with a short timeout while keys can come.

## Steps

Status (2026-12-20): 1 not needed (local sockets instead); 2, 3 and 4 done
(no pings yet; started by `startup`); 5 done up to its milestone
(libwayland-client works; `weston-simple-shm` runs); 6 done in the server
(seat, keyboard, keymap; no focus key; `foot` not tried); 7 and 8 not
started.

1. Loopback (1), in other work; tested there with a TCP stream between two
   programs (BusyBox `nc`: 127.0.0.1 was refused then, 10.0.2.15 had no
   route).
2. Independent of 1-4, can start now: the wire codec and the protocol code
   (5) with host tests; the server's state (objects, surfaces with pending
   and current state, xdg-shell's configure/ack), composing and placement,
   the key translation, all as pure code with host tests.
3. Choices 2, 3 and 4, once loopback's API is known; then the framing.
4. The server, tier 1 without input: `wl_display`, `wl_registry`,
   `wl_compositor`/`wl_surface`/`wl_region`, `wl_callback`,
   `wl_shm`/`wl_shm_pool`/`wl_buffer` (`ARGB8888`, `XRGB8888`), `wl_output`,
   `xdg_wm_base`/`xdg_surface`/`xdg_toplevel` (configure/ack, ping/pong);
   started by `startup`. Milestone: the native test client's window on a
   headless screenshot.
5. `bin/linux`: reaching the server (2), the framing on its connections,
   `memfd_create` and writable `MAP_SHARED` of a memfd, the pixels (4).
   Milestone: `weston-simple-shm`.
6. Keys: `wl_seat`, `wl_keyboard`, the keymap, focus by key. Milestone:
   `foot` usable.
7. Tier 2: `wl_subcompositor`, a `wl_data_device_manager` stub,
   `zxdg_decoration_manager_v1`, `xdg_popup`/`xdg_positioner`.
8. A pointer, when wanted.
