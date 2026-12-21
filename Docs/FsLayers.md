# File layers: per-program paths in the module fs

Status: milestones 1 to 3 done (2026-12-08): the mount table, the memory
layer (`/tmp`), the device layer (`/dev`), the program layer
(`/proc/self/exe`), libposix mounting all three, `data/test/tmptest`,
`data/test/devtest` and `data/test/proctest`. Links for every program from
`etc/links.conf` (2026-12-18, "Links" below). Later: `dev/tty`, shared layers,
`maps`.

## Why

Ports and POSIX programs expect paths that aren't files on a disk. Found in
the ports QOS has (openssl, curl, lua, zlib, cpptrace, libstdc++,
libbacktrace):

| Path | Used by | For |
|---|---|---|
| `/tmp/...` | lua (`os.tmpname`), curl | temporary files |
| `/dev/null`, `/dev/zero` | curl, openssl | nothing, zeroes |
| `/dev/urandom`, `/dev/random` | openssl, libstdc++ (`std::random_device`) | random bytes |
| `/dev/tty` | curl, openssl | the program's terminal |
| `/proc/self/exe` | cpptrace, libbacktrace | the program's own file |
| `/proc/self/maps` | cpptrace (`CPPTRACE_TRY`) | what is mapped where |

Patching each port for each path doesn't scale, and answering them with
special cases inside single POSIX calls (a `readlink` that knows one name)
breaks what those calls mean.

## The idea

The module `fs` gets **layers**: parts of the path space served from
something else than the disk. A program **mounts** the ones it wants, at a
path: `fs::mount("tmp", fs::Layer::MEMORY)`. Mounts are **per program**:
each program has its own table, kept in `fs` by the caller's number
(`programs::current()`, as `channels` keeps connections), and dropped
with everything a layer holds for it when the program ends
(`programs::TOPIC`, `ENDED`).

Every export of `fs` (`exists`, `status`, `size`, `read`, `write`,
`create`, `remove`, `rename`, `entry`) first looks the path up in the
caller's mounts: under a mount point the layer answers, with the path
relative to it; anywhere else the disk does, as before. The root's listing
(`fs::entry("", ...)`) shows the caller's mount points as directories,
after the disk's.

Because it is in `fs`, every way a program reaches files sees the same
paths: libposix (`open`, `stat`, `opendir`), the runtime's
`qos::runtime::stream::File`, QOS's `std::filesystem`, Lua's `io.open`.

### Opt-in, and who pays

- **A program that mounts nothing pays nothing**: no code in the program,
  and in `fs` one lookup in an empty table per call.
- **QOS's own C++ programs** mount what they want themselves (most want
  nothing).
- **POSIX programs** get the usual paths without asking: libposix mounts them
  once, at its first path call (`open`, `stat`, `access`, `opendir`, ...).
  Programs that never call those (most of QOS's own) don't get them, and don't
  carry the code.
- The layers' code is in `fs`, loaded once for everyone, not in each
  program.

### Separate concerns

Inside `Src/modules/fs/`:

| Part | File | Does |
|---|---|---|
| the disk | `disk.cpp` (and `block_devices.cpp`), `fat*.cpp` | as now: the QosFs or a FAT volume |
| the mount table | `mounts.cpp/.h` | per program: mount point → layer; lookup of a path; forgetting ended programs |
| a layer | `layer.h`, `layer.cpp` | what every layer answers: `status`, `read`, `write`, `create`, `remove`, `rename`, `entry`, `forget(program)` |
| memory | `memory_layer.cpp/.h` | files in memory, per program, or shared with its copies (`/tmp`) |
| devices | `device_layer.cpp/.h` | `null`, `zero`, `urandom`, `random`, and those modules add, such as `fb0` (`/dev`) |
| streams | `stream_layer.cpp/.h` | between programs (`streams`), below |
| the program | `program_layer.cpp/.h` | the program's own, as links: `self/exe`, later `maps` (`/proc`) |
| links | `links.cpp/.h` | the links of `etc/links.conf`, for every program, followed on a path before the mounts are looked at (below) |
| the exports | `fs_module.cpp` | follow the links on the path, look it up in the mounts, then ask the layer or the disk |

The exports stay as they are (paths, offsets, buffers: the export ABI); added
are `mount`, `unmount`, `mount_point`, `target`, and for modules only
`inherit`, `add_device`, `add_disk`, `connect` and `disconnect`.

## Layers

### FAT, mounted for every program (`data`)

Not a layer a program mounts: `fs` mounts it itself at boot, at `data`,
for every program and for the kernel and modules too
(`mounts::mount_for_everyone`, at most `FOR_EVERYONE` such points; a
program can't unmount it or mount another layer there; the root lists it
after the program's own points). It serves the boot disk's data
partition, the first FAT partition past the QOS file system's reach
(`fat_layer.cpp` on `fat_files.cpp`, `Docs/PartitionedDisk.md`): the
same files for every program, kept on the disk. A file is executable when
QOS marked it so (`fs::set_flags`: the alias's extension starts with
`QX`, intentionally off-spec, `Docs/Fat32.md`), and files with the
attribute `SYSTEM` are modules (`fs::MODULE`).

### Removable disks, mounted for every program (`card`, `usb`)

`removable_layer.cpp`: a module gives a disk whose medium comes and goes
(`fs::add_disk`: a name, whether something is in it and what, and a function
that reads sectors; the module `usb`, `Usb.md`). At every use of the place the
disk is asked; another medium than before is opened then: the first FAT volume on
its partitions (`ata`'s reader of partition tables, built into `fs` too) or the
whole disk. Without one the place is an empty directory. Read only: what would
change something is refused. One program at a time uses a disk, the others rest
meanwhile (`uptime::nap`), as it does one thing at a time anyway. Small reads take
16KB at once and keep the last four of those. A file that can't be read to its end
(the card is gone) gives an error, not a shorter file: `cat` says so and ends
with 1.

### Memory (`Layer::MEMORY`, milestone 1)

Files in memory, private to the program: what it writes there is gone when
it ends, and no other program sees it, except its copies (`fork`):
`fs::inherit` gives those the same files, gone when the last one ends
(`Mount::holder` in `mounts.cpp`).

- Files and directories (since 2026-12-20: `mkdir`, an empty one removed
  with `rmdir`, renamed with what is in it); each part of a name up to 255
  bytes, not the disk's 12 characters.
- Each file keeps its time (last written) and its flags (`chmod +x`:
  `EXECUTABLE`, also `MODULE`), so a script written to `/tmp` can be run.
- The data is on the kernel heap (modules' `operator new`), so it is
  limited per program: `MEMORY_LIMIT` bytes in all (1MB to start); a write
  past it fails as a full disk would.
- `rename` within the layer only (as across file systems on Linux:
  `EXDEV`).

### Devices (`Layer::DEVICES`, milestone 2, done)

Not files: a type of their own, `fs::Type::DEVICE`, nothing stored, each name
doing what it is when read or written: `null` (reads nothing, takes every
write), `zero` (reads zeroes, takes writes), `urandom` and `random` (random
bytes from QKernel's module `randomness`, `Docs/Random.md`; both the same, as
on Linux since 5.6; writes are taken and dropped), and later `tty` (the
program's terminal, from `channels`). Offsets don't matter. They are listed,
`status` gives them a size of 0 (`fs::size`: `NO_SIZE`), and they can't be
created, removed or renamed. It keeps nothing per program; the devices other
modules add (`fs::add_device`, such as `fb0`) are in a table with a lock
(`device_layer.cpp`).

In libposix: `open` neither creates nor truncates a device (`O_TRUNC` is
ignored), appending and `SEEK_END` don't apply (the position stays as it
is, from 0), `stat` shows `S_IFCHR` with read and write for everyone, as
`/dev/null` on Linux. QOS's `std::filesystem` reports
`file_type::character`.

### The program (`Layer::PROGRAM`, milestone 3)

Mounted at `proc` (libposix does): the directory `self`, and in it links,
a small map per program of name to target, made when the program mounts
the layer (`attach`, from QKernel's list of programs, `programs::info`).
So far one: `exe`, the program's file (`/bin/ls`). Nothing can be written.

**Links** are a type of their own, `fs::Type::LINK`: `fs::status` reports
one (its size is the target's length) and `fs::target(path, out)` gives
its target. `fs` itself never follows a layer's link (`fs::read` on one
gives `NO_SIZE`); following is POSIX's part. The disk's file systems (the
QOS format, FAT) have no links; those of `etc/links.conf` are `fs`'s own
(below), and `fs` follows them.

In libposix: `readlink` gives a link's target, `EINVAL` for anything else
that exists, `ENOENT` for nothing, as POSIX says; `open`, `stat` (and so
`fopen`, `access`) follow links, at most `MAX_LINKS` (8) times, then
`ELOOP`; `lstat` doesn't (`S_IFLNK`). Only a link at the end of a path is
followed (links lead to files). QOS's own `std::filesystem` reports a link
as `file_type::symlink`, without following it. cpptrace finds its program
as on Linux, `readlink("/proc/self/exe")`, without a patch.

`maps` (what is mapped where) only if `CPPTRACE_TRY` should work; it also
needs `mprotect`.

### Streams between programs (`streams`)

Like `data` mounted by `fs` itself for every program, at `fs::STREAMS`
(`stream_layer.cpp/.h`): what `a | b` goes through. `fs::create(
"streams/NAME")` makes a ring of 64KB in memory (as a Linux pipe has), at
most 8 at a time; `fs::write` adds to it, `fs::read` takes out the oldest
bytes, offsets don't matter. `data/test/streamtest` tests it.

- **Only for a family:** the program that made it and all that descend from
  the same first program (`programs::family`); for others it isn't there.
- **Full or empty:** both calls return at once, with `fs::NOT_YET`. The
  waiting is `channels`' (`streams.cpp`: a look every 100 us, resting in
  between, so on a shared core the other side runs). Nothing is ever
  overwritten. At most 4KB at a time goes in whole or not at all.
- **The end:** the ends are counted, as on Linux: `channels` connects one for
  each standard stream led to it (`channels::connect_file`, so `RUN` with
  its path as `in` or `out`), which programs that inherit it share, and
  gives it back when the last of them ended, however it ended. Without
  writers the reader gets what is left and then the end; without readers
  `write` fails, and the runtime raises `SIGPIPE` (exit code 141, unless the
  program ignores it: then `EPIPE`). Before a first writer or reader came,
  the other side waits.
- **The name** is for leading programs to it. The maker removes it once they
  are started (`bin/sh` does); it stays until its last end is given back.
  If the maker ends, that counts as removed.

- **Ends a program holds itself:** `fs::hold(path, end)` counts one more end
  for the calling program, `fs::let_go` gives one back, and those left go
  back when the program ends, however it ends (`fs` sees that as it sees
  ended programs for the mounts, at its next call). A copy of the program
  holds what its original held (`fs::inherit`, before the copy runs, so no
  end goes uncounted in between). A table of `fs::MOST_HOLDS` (64) places,
  a place for each program, stream and end, with a count.

libposix opens a stream by its path as a Linux program opens a named pipe
(`files/fifos.cpp`; mplayer's `-input file=`, `G19Daemon.md`): the ends it
was opened for are held (`O_RDONLY` the reader, `O_WRONLY` the writer,
`O_RDWR` both, as Linux has it) and given back when it is closed; reading
and writing wait unless the descriptor is non-blocking, `poll` and
`select` see it, `fstat` says `S_IFIFO`. Making one by path (`mkfifo`) is
`fs::create`'s alone.

libposix's `pipe` becomes one when an end goes to a program started with
`posix_spawn`, or before a `fork` (then the ends are held, so both copies
have them: `Docs/StartingPrograms.md`); `fs::status` gives how much is in
one, for its `poll`. Linux programs' pipes are libposix's, so `bin/linux`
has the same.

Not there: opening one by path in libposix (`ENXIO`).
`channels` learns of ended programs at the next call to any of its exports:
until then an ended program's end is still counted.

### Local sockets (2026-12-19)

Two-way byte streams between any two programs on the machine, no network
involved (`local_sockets.cpp/.h`; the interface in `qos/modules/fs.h`, the
handles and the wait's `WaitFor` shared with `netstack` and `netsockets` in
`qos/modules/sockets.h`). Native: a program uses them through `fs`'s
exports, no libposix.

- **The calls:** `fs::listen(name)` gives a `sockets::Listener` (names are
  any text, apart from files and streams; `NAME_TAKEN` if another listener
  has it); `fs::open_socket(name)` a `sockets::Stream` to it
  (`NO_LISTENER`); `fs::accept(listener)` the oldest stream that came, with
  the program and group at its other end (`fs::Accepted`): who may use a
  service is the server's choice. `fs::send`/`fs::receive` move bytes
  (`SOCKET_BUFFER`, 64KB, per direction; what is sent before `accept`
  waits for it); `close_socket`, `close_listener`.
- **Nothing waits but the wait:** `send`, `receive` and `accept` return at
  once (`NOT_YET`, as `fs::read`/`write` on a stream);
  `fs::wait_sockets(things, timeout_ms)` waits for several streams and
  listeners: the flow records itself and is woken (`threads::wake`) by
  sending, receiving, closing, connecting or a program's end; its core is
  free meanwhile.
- **The end:** a side closed (by `close_socket`, or its program's end)
  gives the other side what is left and then 0, and its `send` gives
  `NO_SIZE`. Handles are their program's; a copy of it (`fs::inherit`)
  shares them, counted, each closing its own. An ended program's handles go
  back in the boot processor's background work (a mailbox on
  `programs::TOPIC`), so the other side sees the end within a tick also
  while it waits. A handle carries a generation: a closed one never reaches
  a later stream.
- **Passing things** (as `SCM_RIGHTS`; `Docs/SharedMemory.md`):
  `fs::send_passing`/`fs::receive_passing` (the inline overloads
  `fs::send(stream, data, passed)`, `fs::receive(stream, buffer, passed,
  count)`) carry `fs::Passed` entries beside the bytes: a memory token with
  its block's size in pages (a plain number: QKernel checks it when it is
  mapped, it isn't a reference), or one of the sender's own streams or
  listeners. They ride on the first byte of their send (`NOT_YET` unless
  all of them and one byte fit; each takes `PASSED_ROOM`, 16 bytes, of the
  ring's room) and come out with it: a receive stops before a byte that
  carries some, so they stay in order with the bytes; a plain `receive`
  drops them. A stream or listener on its way counts as one of its
  holders (the sender may close its own at once) and becomes the
  receiver's hold, under the same number; unreceived when the receiving
  side closes, it is let go of. Refused (`NOT_PASSED`): one the sender
  doesn't hold, a stream of the same connection. Not collected: a circle
  of streams each only held by being on its way in the next stays until
  one is closed by a program that holds it.
- **No fixed tables:** streams, listeners, holds and waiting flows are
  vectors that grow outside the lock (nothing is allocated or freed under
  it: the boot processor takes it too); a stream's entry and its rings stay
  for the next one.
- **Tested** by `data/test/localsock` (two programs: listen, a taken and an
  empty name, nobody listening, a wait running out, a million bytes there
  and back in pieces that don't fit the ring, 15 ms in QEMU, the end, a
  client that ends without closing, the name free again; passing: a memory
  block written by one program and read by the other, a stream and a
  listener whose sender closed its own, refusals, a plain receive
  dropping): 27 checks, in 32- and 64-bit.
- **libposix's `AF_UNIX`** and `socketpair`, with `SCM_RIGHTS`, are on top
  of these (`PosixSockets.md`), and `bin/linux` translates Linux's
  `AF_UNIX` streams and `SCM_RIGHTS` onto them (`LinuxPrograms.md`).

### Links (`etc/links.conf`)

Names for other paths, the same for every program, where the disk has
nothing: `etc/ssl` for `data/etc/ssl`, so that OpenSSL's `/etc/ssl/cert.pem`
(a directory the QOS volume can't hold under `etc`) is a file on the data
partition. Not a layer that is mounted: a table in `fs` (`links.cpp`),
`fs::LINKS_FILE` read at `fs`'s start and again at `fs::reload_links()`.
The program `ln` writes the file and then asks for that (`ln -s TARGET LINK`,
`ln -d LINK`, `ln` lists them; `UserPrograms.md`).

The file: a line each, the link's path and its target, both from the root
(a leading `/` is allowed), `#` for comments:

    etc/ssl data/etc/ssl

- **Where a link can be:** where nothing is (a link never hides a file or a
  directory), in a directory that is there (or the root): on the disk, or
  under a mount point of every program in its layer (since 2026-12-20:
  `data/linux/usr/bin/grep` for `data/bin/busybox`). So a link never lies
  inside another one. A line that breaks this is said on the screen
  (`etc/links.conf line 3: ...`) and left out; `ln` checks that `fs` took
  it, and otherwise puts the file back.
- **The target** may be anywhere, also under a mount point, and need not
  exist (a dangling link: what follows it finds nothing).
- **Following:** every export follows a link in the middle of a path
  (`etc/ssl/cert.pem` is `data/etc/ssl/cert.pem`), at most `HOPS_LIMIT` (8)
  links for one path. At the end of a path too where the call acts on what
  the path leads to: `read`, `write`, `size`, `create`, `make_directory`,
  `truncate`, `set_flags`, `space`, `entry` (a directory's listing). Not
  where it acts on the name: `status` gives the link (`Type::LINK`, its size
  the target's length), `target` its target (`/data/etc/ssl`), `remove` and
  `rename` don't touch it (they find nothing on the disk; links are
  `etc/links.conf`'s). So libposix sees a link as it sees `proc/self/exe`:
  `lstat` the link, `stat` and `open` follow it, `readlink` its target; QOS's
  own programs read through it without knowing. `ls` lists a link it is
  given that leads to a directory as that directory (not with `-l` or `-d`),
  as GNU `ls` does.
- **Listing:** a directory's entries are its own (the disk's, or under a
  mount point the layer's), then its links, then (the root) the program's
  mount points.
- **Links first:** links are followed before the mount points are looked at
  (2026-12-20; before, a program's own mount point won over a link of the
  same name and links lay only outside mounts).
- **Cost:** while there are no links, one atomic load per call. With links,
  for each hop a look at the caller's mounts and through the table, under
  its lock (`qos::SpinLock`), copying the followed path out; a reload builds
  the new table outside the lock and swaps it.
- **Who may change them:** whoever may write `etc/links.conf` (its group,
  `Docs/FileSys.txt`); `fs::reload_links` is open to every program (it only
  reads the file again). Because a link never hides anything on the disk, a
  link can't take the place of `etc/passwd` or a program.

Checked (2026-12-18, QEMU): `ln -s /data/etc/ssl /etc/ssl`; `cat
/etc/ssl/note.txt` reads the data partition's file, also after a restart
(read at the start); `ls /etc/ssl`, `ls -l /etc` (`ssl -> /data/etc/ssl`);
refused: a name that exists, a directory that doesn't; `ln -d`. ELinks
finds OpenSSL's default `/etc/ssl/cert.pem` through it (HTTPS with the
certificate checked). `tmptest`, `proctest` and
`devtest` pass with a link there.

## How libposix uses it

At its first path call libposix mounts `tmp` (memory), `proc` (the
program) and, from milestone 2, `dev` (devices), and turns `/tmp/x` into `tmp/x` as for any path (a
leading `/` is dropped): `Src/user/compat/posix/files/paths.cpp`, which `open`,
`stat`, `opendir`, ... all go through. Nothing else in libposix changes: `open`, `read`,
`write`, `stat`, `opendir` already go through `fs` by path.

## Locks

`fs`'s disk code has its own locks (one write at a time per volume, the FAT
caches). The new parts each lock their own state, never one lock around the
module:

- the mount table: a `qos::SpinLock`, held only to look up, add or remove
  an entry; a lookup copies the result out and lets go before the layer is
  asked;
- each layer: its own lock around its own state (memory: the files);
- never a layer's lock while holding the table's, or the other way round.

A program's files are used by its threads and its copies, perhaps on several
cores at once, and dropped after the last of them ended: the layer's lock
covers that.

## Limits

- At most `PER_PROGRAM` (8) mount points per program, `SLOTS` (256) of all
  programs together.
- Mount points are one name at the root (`tmp`, `proc`, `dev`).
- Each layer at most once per program (a layer keeps its files by program,
  not by mount point).
- Memory: `MEMORY_LIMIT` per program.

## Milestones

1. **The mount table and the memory layer**: `fs::mount`/`unmount`,
   `Layer::MEMORY`, the exports going through the table, the root listing
   the mount points, forgetting ended programs. libposix mounts `tmp`. A
   test program writes, reads, lists, renames and removes files in `/tmp`
   through POSIX and through `fs` directly, and another program doesn't
   see them.
2. **Devices** (done): `Layer::DEVICES` at `dev` (`null`, `zero`,
   `urandom`, `random`), `fs::Type::DEVICE`; libposix mounts it.
   `data/test/devtest`; checked on the E-350 too (through `probed`).
3. **The program** (done): `Layer::PROGRAM` at `proc`, `self/exe` a link
   (`fs::Type::LINK`, `fs::target`); libposix's `readlink`, `lstat` and
   link following; cpptrace without its patch. `data/test/proctest`.
4. Later: `dev/tty`, shared memory layers (one `/tmp` for several
   programs), `maps`.

## Open questions

1. Whether a shared `/tmp` (one for every program, until restart) is
   wanted besides the private one.
2. Whether memory files count against the program's data limit
   (`limits`), or only against `MEMORY_LIMIT`.
