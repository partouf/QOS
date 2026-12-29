# Shared memory between programs

Built (2026-12-19; below, "Built"): the calls in QKernel, libposix,
`bin/linux`, the Wayland server, and `/tmp`'s blocks; the choices were the
user's. Not built: `MAP_SHARED | MAP_ANONYMOUS` shared with a `fork`'s copy,
waiting on shared memory (choice 9). Pages that two
programs (or one program twice) map at the same time, both seeing every
write. Related: `Wayland.md` (its users first: `wl_shm` and the keymap),
`FsLayers.md` ("Local sockets": handing over a handle),
`PosixSockets.md` and `LinuxPrograms.md` ("Sockets": `SCM_RIGHTS`),
`Kernel.md` (paging), `Threads.md` (waiting).

`Wayland.md`'s "Decided (2026-12-19)" says buffers go through the stream or a
module in between, "a new kind of page or frame shared between programs only
if neither works". This is that new kind, written down so the choice can be
made with it in view; it doesn't replace that decision.

## What there was before

- The memory calls (`qos/abi/syscall.h`): `GROW_HEAP`, `MAP_PAGES` (zeroed
  pages at an address the program picks, between `0x400000` and
  `0x10000000`), `PROTECT_PAGES` and `UNMAP_PAGES` (only on `MAP_PAGES`'s
  pages, on the caller's core for its TLB, refused while the program has
  threads). `COPY_PROGRAM` copies every page the program owns.
- `paging::SHARED` (`qos/kernel/paging.h`): a frame the space doesn't own;
  `destroy_space` leaves it. Libraries' code and the trampolines use it;
  `linker.cpp` counts a library's users and frees its snapshot after the
  last. Frames themselves have no counts.
- Only QKernel writes page tables. A module can't map pages into a program,
  and `fs`'s `/tmp` lives on the kernel heap, whose page tables every space
  shares: its pages can't be given to one program alone.
- Programs in one program share everything already (threads).
- `bin/linux`: `mmap(MAP_SHARED)` of a file is a private copy, read-only;
  no `memfd_create`. libposix: no `mmap` of files, no control data in
  `sendmsg`/`recvmsg`.

## Decided (2026-12-19)

- **What touches memory is a system call**, and as few calls as possible:
  extend the memory calls there are before adding one.
- **A system call makes a token** (a "virtual fd"), and QKernel keeps the
  record of each in its own memory: the block (its frames), the rights, the
  creator, and the program that claimed it.
- **The lifetime is a count of mappings**, kept by `MAP_PAGES`,
  `UNMAP_PAGES` and a program's end (below). A token's record may exist
  without pages (made by `TOKEN`, not mapped yet).
- **A block is whole pages where `MAP_PAGES` puts them** (option 3 of three:
  not a region object made apart, nor fixed slots in an area of their own).
  Page-aligned by construction; the kernel never sees a byte count or an
  offset. Bytes exist only above it (Wayland's pool size, `ftruncate`),
  rounded up there.
- **The token is a random number**: drawn by QKernel with `randomness`
  (`Random.md`), from 1000 to `INT_MAX`, one register.
- The frames are freed when the last mapping of the block is gone (its
  creator's included). A program's end drops its mappings.
- **The first program to map a token claims it** (against guessing,
  choice 2): from then on only that program may map with it (again: a
  remap when the block grows). The creator claims its own token with its
  first `MAP_PAGES`; every token handed to another program is a new one
  derived for it (`bin/linux` and libposix derive one per `SCM_RIGHTS`
  send, the Wayland server one keymap token per client). Open to a guesser
  are only tokens sent and not yet mapped, a few, for milliseconds; a theft
  in that window is noticed, not prevented: the real receiver gets
  `CLAIMED`, an answer of its own, and ends that peer. A receiver named at
  derivation (`TOKEN`'s EDX) stays possible on top later.
- **Tokens travel in `fs`**, for `SCM_RIGHTS` (choice 8 i, without
  binding): a queue of numbers at their byte offsets beside each local
  socket's ring, the conditions under "Narrowed" below.
- **The creator pays**: a block's pages count against its creator's `DATA`
  limit (growing too), not against the programs that map it.
- **Only the creator's token derives**: `TOKEN` (token, Protection) with a
  derived token is `ERROR`.
- **Shared pages are never executable**: `PROTECT_PAGES` refuses
  `EXECUTABLE` on such a mapping.
- **A waiting entry counts against the ring's room**, as in Linux: its size
  (about 12 bytes) as bytes; a sender that fills the ring waits as for
  bytes. No limit of its own.

## Built (2026-12-19): the kernel part

- `qos/kernel/shared_pages.h`, `Src/cpp/kernel/memory/shared_pages.cpp`: the
  records (blocks, tokens, mappings) on the kernel heap, under a lock of
  their own; tokens from `randomness::fill`. `TOKEN` (24) and `MAP_PAGES`'
  token in `syscall.cpp` (`CLAIMED` = 3 its own answer), `UNMAP_PAGES` and
  `PROTECT_PAGES` of shared pages in `program.cpp` (whole mappings only;
  never executable, writable only with a writable token; `SHARED` kept),
  `COPY_PROGRAM` counts the copy's mappings (`shared_pages::copy`), a
  program's end drops its mappings and the blocks it never mapped
  (`shared_pages::release`, before `destroy_space`).
- Pages are `USER | SHARED | BY_PROGRAM | NO_EXECUTE`, mapped and zeroed
  outside the lock; a map under way counts as a mapping, so the block can't
  go meanwhile; on an AP, `UNMAP_PAGES` unmaps the pages before the count
  drops, so their frames are freed only after.
- Programs: `qos::runtime::make_token`, `derive_token`, `map_shared_pages`
  (`qos/runtime/pages.h`); `unmap_pages` and `protect_pages` as before.
- Accounting: `MAP_PAGES`' pages count against no limit today (only the
  heap's against `DATA`); a block's pages are its creator's in the same
  way, so nothing new is counted. (Held blocks, for `/tmp`, are counted:
  below.)
- Test: `data/test/shmtest` (`TEST_PROGRAMS`): refusals (unknown token, the
  wrong size, pages taken, a part unmapped, executable, writable through a
  read-only token, deriving from a derived one), a second mapping in one
  program, tokens handed to another program (itself as `reader`), claimed,
  writes seen both ways, growing (a second mapping follows), a copy
  (`COPY_PROGRAM`) sharing it, the token gone after the last unmap, a
  block's frames taken once and all given back (counted once no other
  program takes frames). Passed in 32- and 64-bit, two and six
  processors, 6GB, classic paging.
- libposix (`Src/user/compat/posix/shared_memory.{h,cpp}`): `memfd_create`
  is a descriptor kind holding a token. The descriptor keeps the block
  mapped where only it uses it (its home), so `read`, `write`, `pread`,
  `pwrite`, `lseek`, `fstat` and `ftruncate` (and `bin/linux`'s
  `fallocate`, mode 0 only, which grows it) work without a map of the
  program's; growing maps the block whole at a new home with the new size
  (the old home's following pages may be someone else's), so maps made
  before keep the old size. `mmap(MAP_SHARED)` maps the block once more
  (read-only without `PROT_WRITE`); `MAP_PRIVATE` with `PROT_WRITE` is a
  copy of the program's own; `munmap` of the address `mmap` gave. Where:
  a placement (`shared_memory::set_placement`), by default after the
  program's image (`__ctors_end`) below `0x10000000`. For `SCM_RIGHTS`:
  `token_for_another(fd)` derives a token (and says the block's pages),
  `adopt(token, pages)` makes a descriptor for one received. Only the
  creator derives: a received memfd can't be passed on.
- `bin/linux`: `memfd_create` (356, 64-bit 319) through libposix, `mmap`
  and `munmap` of such a descriptor too, placed among the program's pages
  by its own map of them (`placed`, beside `taken`: never given back by
  `give_back_pages`); `pwrite64` was missing and is there now.
- Test: `data/test/memfdtest` (`Src/user/memfdtest/memfdtest.c`), plain C,
  also built for Linux (`data/test/linux_memfd`, `make_test_disk.sh`):
  passes on Linux itself, natively and through `bin/linux`, in 32- and
  64-bit, two and six processors.
- `SCM_RIGHTS` in `bin/linux` (`Src/user/linux/sockets.cpp`): Linux's
  control data translated to libposix's and back (`LinuxPrograms.md`,
  "Sockets"); `data/test/linux_unix` passes a memfd and a socket between
  two Linux programs, 32- and 64-bit. The `fs` side and libposix's
  `AF_UNIX` are the sockets session's (`FsLayers.md`, `PosixSockets.md`).
- The Wayland server (`Src/user/wayland/shared_memory.{h,cpp}`): a client's
  pool mapped from the token it sent (`SharedPool`), the keymap in a block
  of the server's own, each client given a read-only token (`SharedCopy`).

## Built (2026-12-23): held blocks, for `/tmp`

The files of `fs`'s memory layer (`/tmp`) keep their contents in blocks
too, so that `/tmp` is limited by the program's memory limit and not by
the kernel heap (`Docs/FsLayers.md`, "The contents in blocks of pages").
A module can't map pages, so these blocks are a kind of their own:

- **Held** (`Block::is_held`): made by a module for a program
  (`shared_pages::make_held(owner)`, the module `memory`'s `make_held`),
  with a token like any block, but never mapped: `map` and `derive_token`
  refuse it, so a program can't reach it even if it guessed the token.
  It lives until the module frees it (`free_held`): no count of
  mappings, and `release` at a program's end skips it, since a copy of the
  program may still use the same `/tmp`. The lifetime is the module's to
  keep: fs frees a file's block when the file goes, or when the last
  holder of its `/tmp` does.
- **Read and written by QKernel** (`write_held`, `read_held`,
  `shrink_held`): a page at a time through `SCRATCH_PAGE`, so on the boot
  processor only; the module `memory`'s exports hand each part (64KB) over
  with `forwarded_calls::call` (the caller's space active, so the data may
  be the calling program's own buffer). Being carried out there one at a
  time is also what keeps a block's frames from changing under them; the
  lock is taken only to find the block and to change its page count
  (which `held_pages` reads on any processor). A block's frame list grows
  by doubling (`Block::room`), so a file written 4KB at a time isn't
  copied over and over.
- **Accounting**: a held block's pages are charged to its owner
  (`Block::creator`, the program whose `/tmp` it is). A write grows a block
  only as far as the caller's `DATA` limit less its heap and the owner's
  held pages (`program::data_room`) and the free frames; `grow_heap`
  counts the program's held pages with its heap. So `DATA` (`RLIMIT_DATA`)
  covers heap and `/tmp` together. The other blocks (`TOKEN`,
  `MAP_PAGES`, `memfd_create`) still count against no limit, as above:
  unchanged.
- Tested by `data/test/tmptest` (`UserPrograms.md`), with `shmtest` and
  `memfdtest` unchanged and passing: 2GB and 6GB (the blocks' frames
  above 4GB), two and six processors, 64-bit.

## The calls, sketched

One new call, one extended. `MAP_PAGES`' EDX is 0 in every program now (the
runtime's `system_call` passes 0 for an argument not given), so a token
there changes nothing for them.

```
TOKEN        EBX = 0 -> EAX = a new token: writable, no block yet
             EBX = token, ECX = a Protection -> EAX = a new token for the
             same block, with at most that right (READ_ONLY: for the
             reader); ERROR if the token is unknown or the right is more
             than its own
MAP_PAGES    EBX = address, ECX = pages, EDX = token (0: private, as now)
             -> EAX = 0:
             - the token has no block yet: the new zeroed pages are its
               block (the caller is its creator);
             - it has one: that block is mapped there, USER | SHARED, with
               the token's right (pages: the block's size);
             the first program to do either claims the token;
             CLAIMED if another program has; ERROR as now, or for an
             unknown token
PROTECT_PAGES, UNMAP_PAGES   as now, also on such a mapping (never more
             than the token's right)
```

The lifetime is a count of mappings in the block's record, kept by the
memory calls themselves (no call of its own):

- `MAP_PAGES` with the token: +1 (the creator's first one too);
  `UNMAP_PAGES` of such a mapping: -1; a program's end: -1 for each of its
  mappings, before `destroy_space` (which leaves `SHARED` pages alone).
- At 0 the frames are freed, and the records of the block's tokens go with
  them: a token presented after that is unknown.
- The count is per block, not per token: a read-only token derived from the
  writable one counts on the same block.
- `UNMAP_PAGES` on the caller's core changes a count other programs share:
  the record under a lock of its own (`SpinLock::Hold`), only for the
  update; the frames are freed after it.
- `COPY_PROGRAM` copies `SHARED` pages as `SHARED`: +1 for each such
  mapping it copies.
- Unmapping part of a mapping: refused (a mapping counts once, whole), or
  the count per page.
- A token from `TOKEN` that is never mapped has a record and no block
  (decided, 2026-12-19: that is fine). It goes at its creator's end (the
  record keeps the creator).

## Narrowed, and decided (2026-12-19)

Worked out between three sessions (this one, the Wayland server's, the
sockets'), from the choices below, and confirmed by the user: these points
are decided. Where they name options (2 a and b), the choice is the one
under "Decided" above.

1. **`fs` doesn't bind tokens to receivers** (choice 1, 8): that would need
   a `MODULES_ONLY` memory export, against "memory = system calls". A
   client couldn't bind towards the server anyway (it isn't told the
   server's program). So nothing holds a block in flight (4 b is gone):
   the sender keeps its mapping until the receiver has mapped it (4 a). A
   Wayland client does: it keeps a pool mapped until it destroys it.
2. **A token that is unknown gets `ERROR`, never the end of the program**
   (choice 2 c dropped). The one who maps a token often didn't choose it:
   the Wayland server maps whatever a client sends in `create_pool`, so a
   made-up token would end the server and every client with it. And
   "never existed" can't be told from "stale" (a pool destroyed while the
   server maps it, a normal race) without remembering every retired token
   (unbounded) or a generation that eats the random bits. The server
   answers an unknown token by ending only that client
   (`wl_shm.invalid_fd`). Against guessing (2^31 / N calls for N live
   tokens: ~21M calls for 100, minutes) the user decided on claiming by
   the first mapper (under "Decided"); what was weighed besides:
   - a. **Bound at derivation by the sender**: `TOKEN` EBX = token, ECX = a
     Protection, EDX = a receiver's program (0: anyone) -> a token only
     that program may map. No `fs` in it, three registers. The server
     knows a client's program (`fs::Accepted::program`); a client would
     need `fs` to export its peer's program (cheap, not there now). After
     `COPY_PROGRAM` the receiver may be a copy: bound to the program and
     its copies, or only to the one named.
   - b. **A failure is charged**: a count of unknown tokens that ends a
     program after some number. Charged to the mapping program it punishes
     the Wayland server for its clients' made-up tokens, so it only works
     with a: a bound token's failure is charged to the program it was
     bound to, or to its sender. Alone, a is the answer to guessing. (No
     rest in the call: `MAP_PAGES` and `TOKEN` run on the boot processor,
     where a rest would stall every program's calls and the network; a
     delay would have to be the caller's core refusing the call for a
     while.)
   Claiming by the first mapper was first rejected here ("a thief who
   redeems first wins"); with a new token per receiver the window is only
   a token's time in flight, and a theft shows as `CLAIMED`.
3. **Growing in place** (choice 5 c): `MAP_PAGES` with a writable token and
   more pages, right after the caller's mapping of the block, grows the
   block; the old contents stay, the client keeps writing at the same
   addresses. `ERROR` if the pages after it are taken: the library then
   maps the whole block elsewhere with the same token (a remap; the block
   is the token's, not the address's). libposix and `bin/linux` choose
   the address anyway and leave room after a shared mapping. Others map
   again at the new size: the Wayland server at `wl_shm_pool.resize`
   (`PoolMemory::grow`) maps the larger block at a new address, then
   unmaps the old one, so the count never reaches 0 in between. **So one
   program may map the same block twice**, each mapping counted.
4. **Whole blocks only** (choice 4 of the sketch): a mapper maps the whole
   block; `UNMAP_PAGES` of part of a shared mapping is refused. `mmap`
   with an offset into a memfd maps the whole block and returns base +
   offset (offset page-aligned). The Wayland server maps whole pools;
   buffers are offsets and strides inside, checked against the pool's
   size (`shm.cpp`).
5. **Memory tokens only, and QKernel's record has no kind**: passing a
   socket or pipe end is `fs` moving a hold of its own from sender to
   receiver (it keeps who holds what already), no QKernel involved. The
   kind lives in `fs`'s queue entry (8 i), not in the token record.
6. **Revoking** (choice 7): a token ends with its block's last mapping; no
   call to end one sooner until a reader must be cut off while the block
   lives.

`SCM_RIGHTS`: `fs` carries the numbers in order with the bytes (8 i without
binding; decided), not a framing of libposix's and `bin/linux`'s own on such
sockets (`Wayland.md` choice 3), which every native peer would have to parse
too. The sockets session finds the queue acceptable in `fs`'s design:

- an entry {byte offset, kind (`MEMORY_TOKEN`, `FS_STREAM`,
  `FS_LISTENER`), number} per direction, beside the ring; the vector grown
  outside the lock (`make_room`/`has_room`), nothing freed under it;
- `receive` stops at an entry's offset, so the numbers come out with the
  bytes they ride with (as Linux: control data belongs to the first byte of
  its `sendmsg`);
- (built with `PassedKind::MEMORY`, `STREAM`, `LISTENER`, 16 bytes of room an
  entry, as `send` and `receive` with `Passed`: `qos/modules/fs.h`)
- `fs.h`: `send(stream, bytes, span<const Passed>)` and `receive(stream,
  buffer, span<Passed> out, count)`, or a separate `take_passed(stream,
  span<Passed>)`; `wait_sockets` needs no new bit (entries always come with
  bytes);
- unreceived at a close or a program's end: a memory token needs nothing
  (not a reference), an `fs` handle's hold is dropped;
- an entry counts against the ring's room (decided, under "Decided").

Uses checked against it: the keymap (the server: `TOKEN` 0, `MAP_PAGES`,
write the XKB text, `TOKEN` (token, `READ_ONLY`), that token to every
client's `wl_keyboard.keymap`; clients map it read-only, `bin/linux` serves
the `MAP_PRIVATE` that `wl_seat` 7 asks for as a read-only mapping or a
copy; a bearer token leaks nothing, the keymap is public) and `wl_shm`.

## Choices

The options as they were weighed; what was chosen is under "Decided" and
"Narrowed, and decided" above. Where a block is mapped (6) follows from
`MAP_PAGES`: the caller picks, in its range. Nothing is open.

### 1. Where the calls live: decided, system calls

What programs call is the sketch above. Open: `fs` binding a token to a
receiver (8 i) needs a way in from a module. Either a `MODULES_ONLY` export
of QKernel (memory work, but not a program's call), or `fs` doesn't bind and
the token stays as it is (choice 2).

### 2. Who may present a token

A 31-bit token is guessable by anyone allowed to try: a sweep of the range,
a few microseconds a try, takes about an hour on one core, less with many
live tokens.

| | How | Gains | Costs |
|---|---|---|---|
| a. **Bearer** | anyone with the number maps the block | any channel: a socket, arguments, a file, a copy of the program | leaked or guessed is access; revoking hits every holder |
| b. **Bound to a receiver** | made for one program number (by the creator, or by `fs` at receive, 8 i); only it may map | a guessed or leaked token grants nothing to others; 31 bits are plenty | the receiver's number must be known: a server learns the client's from `fs::accept` (`fs::Accepted::program`), a client isn't told the server's (`fs` would have to export it); after `COPY_PROGRAM` "the peer" is a set of programs |
| c. **A wrong token ends the program** (or a few) | as the kernel ends a program for other faults | each guess costs a program start; honest programs never present a wrong one | bearer otherwise; harsh for a stale token (a block gone meanwhile) unless that answers differently from "never existed" |
| d. **Owner and clearance** | the block has a clearance and read/write bits, as files in `qosfs` | a model QOS has | coarse: a whole clearance, not one peer |

They combine (b with d, a with c). In the 64-bit image a register holds 63
random bits, which a sweep can't reach, but then the ABI differs between
the widths.

### 3. Rights

In the sketch a token carries one right, and `TOKEN` derives a lesser one
for the same block: the creator keeps the writable token and gives the
read-only one. Open: whether a derived token may be derived again, and
whether ending the writable token ends those derived from it.
- Wayland needs only writable for the client (the creator) and read-only
  for the server (`wl_shm`), the other way round for the keymap.
- Executable shared pages: refused, or only read + execute (never writable
  and executable at once, as `PROTECT_PAGES`).

### 4. Lifetime of a block, and of a token in flight

The count is of mappings (the sketch): a token isn't a reference, so a
block whose last mapping goes before the receiver maps it is gone, and the
token with it.

- a. **That is fine**: the sender keeps its mapping until the receiver has
  it (a Wayland client does: it draws in the pool; the server's keymap
  likewise). A late token is an error the receiver sees. Nothing beyond
  the count.
- b. **`fs` holds the block while the token is in flight** (8 i): a
  reference from send until receive or the stream's close.
- c. **A token is a reference until it is redeemed or revoked**: a block
  can outlive all mappings; a lost token keeps its frames (a leak until
  the creator's end, or a time limit).

Who pays: the creator's `DATA` limit, every mapper's, or the creator's
only while it lives (after it, the frames count against no one).

### 5. Growing a block

`wl_shm_pool.resize` (grow only) follows a window's resize; here a window
resizes only on a placement change, so rarely. The client goes on writing
at the same fd and offsets after it, so whatever happens must be invisible
to it: same addresses, old contents in place.

| | How | Gains | Costs |
|---|---|---|---|
| a. **Fixed at the first share** | a block can't grow; `bin/linux` makes a new one at `ftruncate` and copies | simplest kernel | the client's addresses change: `bin/linux` must map the new block where the old one was (unmap, map), and the receiver needs the new token, which Wayland doesn't send (the server keeps the old pool's fd) |
| b. **Grow only while unshared** | `ftruncate` before the first send is free; after it, as a | covers clients that size the pool once (weston-simple-shm) | foot's resize falls into a |
| c. **The kernel grows the block** (`MAP_PAGES` with the token and more pages, as in the sketch) | new frames after the old ones, the same token; each holder maps the larger block again (the old frames are the same: no copy) | invisible to the client; the server only maps again at `PoolMemory::grow` | the creator's pages after its block must be free: `MAP_PAGES` space reserved for growth, or the block moves in the creator too (then it is a again for it) |
| d. **Reserve address space at the first `MAP_PAGES`** | a maximum given with it: room after the block stays unmapped, the block grows into it | addresses never move | the maximum is a limit chosen up front |

### 6. Where a block is mapped

- a. **The caller picks** (as `MAP_PAGES`): inside `MAP_PAGES`' range
  (`0x400000`..`0x10000000`, 252MB, shared with `bin/linux`'s `mmap`), or
  an area of its own.
- b. **The kernel picks and returns the address** (`mmap(NULL)`): no wrong
  address possible; a search for a free range in an area of its own.
- The same block lands at different addresses in different programs either
  way: pointers inside it aren't valid across them (offsets are).

### 7. Unmapping and revoking

- Unmapping is the caller's own: on its core, as `UNMAP_PAGES`, refused
  while it has threads (no TLB shootdown); a shared core's CR3 switch
  flushes anyway.
- Revoking a token: a. new mappings refused, existing ones stay; b.
  existing ones torn down too, in other programs' spaces, on their cores
  (the boot processor can't reach another core's TLB: a request to that
  core, as `PROTECT_PAGES` is carried out there).

### 8. Handing a token over a local socket (`SCM_RIGHTS`)

`fs`'s local sockets carry bytes only (`Src/modules/fs/local_sockets/`).
`fs` knows both ends: `Connection` keeps the client's program and clearance,
`accept` hands them to the server, the holds list knows who holds the
server's side.

| | How | Gains | Costs |
|---|---|---|---|
| i. **Control data in `fs`** | `send_with(stream, bytes, token)` / `receive_with`: a queue of tokens per direction, each at the byte offset it rides at, so it stays in order with the bytes; at receive `fs` binds the block to the receiving program (2 b) through a `MODULES_ONLY` export (1) | binding without either side knowing the other's number; guessing stops mattering; `fs` can hold the block in flight (4 b) | an API change in `qos/modules/fs.h`; `fs` allocates nothing under its lock (vectors grown before taking it: `make_room`/`has_room`), so the queue must follow that |
| ii. **An envelope in the stream** | the token's value inside the bytes (`Wayland.md`, choice 3) | no `fs` change | `fs` never sees it: binding needs the receiver's number from the sender, which a client doesn't have; bearer then |

Binding by `fs` in i is dropped (Narrowed 1): `fs` carries the numbers in
order with the bytes, nothing more.

Other handles Wayland passes later: a pipe's write end (the clipboard, tier
2), a stream, not memory; the same path would carry it if (i) takes handles
of several kinds.

### 9. Waiting on shared memory

- Not needed for Wayland: its notifications (`release`, frame callbacks)
  come over the socket, and `fs::wait_sockets` waits for those.
- Later, for rings in shared memory: a futex-like wait keyed by (block,
  offset), built on `threads::prepare_wake`/`wait_for_wake`/`wake`
  (`MODULES_ONLY` now). Events are 32-byte messages, not for "data
  changed" at rates.

## libposix and `bin/linux`

Each has its own descriptor table and its own sockets code (libposix:
`Src/user/compat` `descriptors.h`, `sockets.cpp`; `bin/linux`:
`Src/user/linux/sockets.cpp` on `netsockets`), so both get it, separately:

- A new descriptor kind whose state is (token or block, size), behind a
  small fd, as sockets are behind handles. The token is never the fd:
  Linux programs expect small numbers (`select`'s `fd_set` stops at 1024,
  `open`/`dup` give the lowest free one).
- `memfd_create`: `TOKEN`; `ftruncate`: `MAP_PAGES` with it at the size
  rounded up to pages; growing as 5 decides.
- `mmap(MAP_SHARED)` on such a descriptor: the creator's block where it is,
  or `MAP_PAGES` with the token in a receiver. `MAP_SHARED | MAP_ANONYMOUS` before
  `fork`: a block shared with the copy (`COPY_PROGRAM` would map it SHARED
  in the copy instead of copying it).
- `sendmsg`/`recvmsg` with `SCM_RIGHTS`: 8 decides. `AF_UNIX` on `fs`'s
  sockets is the same work in both (`bind`/`listen` `fs::listen`, `connect`
  `fs::open_socket`, `poll` `fs::wait_sockets`); `socketpair` is built
  without a new `fs` export (a listener on a name of its own).
- Shared between the two: only a thin wrapper over the kernel calls in
  `qos/runtime`, not the descriptor layer.

## Its users

- **`wl_shm`** (`Src/user/wayland`, `Wayland.md`): the client creates and
  writes, the server maps read-only. The server copies the damaged rows at
  `wl_surface.commit` and releases at once (`server::PoolMemory::read` in
  `server/seams.h`, now backed by `pread` in the host tests); with shared
  pages that read is a `memcpy` from the mapping. The server must survive
  the client unmapping or ending: it does when its mapping keeps the
  frames. Pools: one per buffer (weston-simple-shm, never resized), or one
  per window, grown with the window (foot).
- **The keymap** (`wl_keyboard.keymap`): the server creates a read-only
  block with the XKB text (`Handles::share` in `seams.h`), the client maps
  it.
- Later: presenting straight from a client's pages (no copy at commit,
  release later): the server holds the mapping until release, and
  `display` or a copy engine reads the frames.
- `fork` with `MAP_SHARED | MAP_ANONYMOUS`; rings between a daemon and its
  clients (with 9).

## Docs this touches

`FsLayers.md` "Local sockets", `PosixSockets.md` "What works, and the
limits", `LinuxPrograms.md` "Sockets", `Wayland.md` choices 3 and 4 and
"Decided", `Kernel.md` (paging), `qos/abi/syscall.h`.
