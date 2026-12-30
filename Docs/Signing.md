# Signed modules and programs

QKernel checks a signature on everything that runs with the system's
privileges before it uses it: every module, and every program (with its
shared libraries) that runs with clearance 0, 1 or 2. `sbin/update`, a daemon
of clearance 1, replaces modules, and only with files that carry a valid
signature. Monocypher (`third_party/monocypher`, already in QKernel for
`Docs/Random.md`) does all of the cryptography.

## The choices (the user's)

- **What is checked:** the modules, all of them (also `pci`, `ata` and
  `fs`, which stage 2 brings in through the BIOS: QKernel checks them in
  memory before it links them), and the programs and libraries that run
  with clearances 0 to 2 (`programs::CLEARANCE_DAEMONS` and below), when they are
  loaded. Programs with clearances 3 to 9 need no signature.
- **Unsigned or badly signed:** refused, unless the image is a
  development image: that loads it, with a warning line.
- **Trust:** a key file of clearance 0, `etc/trusted_keys`, read by QKernel.
- **Two signing keys** on the build machine: a development key without a
  passphrase, which every build uses, and a release key with one.
- **A clearance-1 updater** replaces modules and QKernel; its changes take
  effect at the next boot.

## Development and release images

QKernel knows which it is from how it was built: `QOS_RELEASE=1` in front
of `./build.sh kernel` (`tools/cxxflags.sh` adds `-DQOS_RELEASE`, as
`QOS_PAE` adds its define) makes a release QKernel; anything else (the
normal `./build.sh`, `./compile.sh`, QEMU, the E-350) a development one.
The boot says which (`Signatures: development image, 2 trusted keys`).

|                              | development image          | release image          |
|------------------------------|----------------------------|------------------------|
| signed with a `release` key  | used                       | used                   |
| signed with a `development` key | used                    | refused (the key file's `development` lines are ignored) |
| unsigned, or a key not listed, or a signature that doesn't match | used, with a warning line | refused |

A choice made at build time, not in the key file, so that a key file with
a development key in it (by mistake) can't turn a release QKernel into a
lenient one. Give `QOS_RELEASE=1` to every build of a release image, as
`QOS_PAE`: `./build.sh kernel data` at least (`data` writes the key file).

## The key file: `etc/trusted_keys`

Text, one key per line: the word `release` or `development`, spaces or a
tab, then the Ed25519 (Monocypher's EdDSA, below) public key as 64
hexadecimal digits. Empty lines and lines starting with `#` are ignored;
any other line is counted as bad and ignored (the boot says how many).

    # QOS's trusted signing keys
    development 0f1e2d3c4b5a69788796a5b4c3d2e1f00f1e2d3c4b5a69788796a5b4c3d2e1f0
    release     00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff

- **Its own clearance must be 0** (`programs::CLEARANCE_SYSTEM`): only that clearance
  may change it (`fs`: a program changes only files of its clearance or a
  higher number), and no program runs with clearance 0. Stage 2 loads it only
  when it is of clearance 0; a key file of another clearance counts as missing.
- **Loaded by stage 2:** `pci`, `ata` and `fs` are linked before QKernel
  can read a file itself, so stage 2 loads the key file next to them (one
  more `load_boot_file` and the clearance checks: 76 bytes) and hands it over in `BootInfo::files`. QKernel parses it once,
  before it installs the first module, into a table on its heap (as many
  keys as the file has). A missing key file means no trusted keys: a
  release image then refuses every module and cannot boot; a development
  one warns for each.
- **Written by the build** (`./build.sh data`, `./compile.sh data`):
  `Output/trusted_keys.prt` from the public halves of the keys on the build
  machine: a development image lists the development key and the release
  key (if there is one yet), a release image (`QOS_RELEASE=1`) only the
  release key. Put with `-g 0`.

## The signature: a trailer

`mods/` and `bin/` were full (25 files per directory, until 2026-12-30), so a
signature isn't a file of its own: it is appended to the file it signs. A signed file
is

    content (N bytes) | block table | trailer (96 bytes)

- **The block table:** for every 4096-byte block of the content (the last
  one shorter), its BLAKE2b hash of 32 bytes, in order: `ceil(N / 4096) *
  32` bytes.
- **The trailer**, little-endian (`qos/signed_file.h`, `Trailer`):

  | Offset | Size | Field |
  |---|---|---|
  | 0  | 8  | magic `QOS-SIGN` |
  | 8  | 4  | version, 1 |
  | 12 | 4  | content size N |
  | 16 | 4  | block size, 4096 |
  | 20 | 4  | permissions: bit 0, `WRITABLE_CODE` (below); an unknown bit counts as not signed |
  | 24 | 8  | key id: BLAKE2b of the public key, 8 bytes long |
  | 32 | 64 | signature |

- **What is signed:** the BLAKE2b-512 digest of the trailer's first 32
  bytes followed by the block table. So the signature covers the size,
  the key id and, through the table, every byte of the content.
- **The algorithm:** Monocypher's EdDSA (`crypto_eddsa_sign`/`_check`):
  Ed25519's curve and scheme with BLAKE2b-512 where RFC 8032 has SHA-512.
  Standard Ed25519 needs Monocypher's optional SHA-512 file
  (`src/optional/monocypher-ed25519.c`), which isn't in `third_party`; the
  BLAKE2b one is already in QKernel, so nothing new comes in. What it
  costs: keys and signatures can't be checked with other Ed25519 tools
  (OpenSSH, signify). Adding the optional file later would change only the
  two calls and the version number.
- **Why a table of blocks and not one hash:** QKernel reads a program a
  piece at a time, straight into its pages, in the order the ELF file
  asks (headers, then each segment, then each library's): it never holds
  the whole file and doesn't read it front to back. With a hash per block,
  each piece is checked as it is read, from the very read that puts it in
  memory: there is no moment between checking a file and loading it in
  which someone could change it (the table is read once, checked against
  the signature, and kept by QKernel). A module is in memory as a whole
  anyway, and is checked the same way.
- **The ELF stays as it was:** the loaders get only the content (QKernel
  passes a module's first N bytes on, and a program's file looks N bytes
  long), and an unchecked load of a signed file (a program with clearance 4,
  an older QKernel) ignores the bytes after the ELF data as it always did.
  Signing a file again replaces its trailer and table.

## What is checked where

- **Modules** (`Src/cpp/kernel/detail/module_installation.cpp`, then
  `qos::signatures::check_image`, `Src/cpp/kernel/loading/signatures.cpp`):
  each image, from stage 2's memory or `files::read_whole`, before
  `module::load`; only the content is loaded. The warning or refusal is
  printed once per module (the install rounds retry modules whose imports
  aren't there yet, and check them each time).
- **Programs** (`Src/cpp/kernel/programs/run_program.cpp`): a program
  started with clearance 2 or lower is read through
  `qos::programs::detail::SignedFiles` (`programs/detail/signed_files.cpp`)
  instead of straight from the disk. For each file (the program, each
  library) it reads the trailer and table first and checks the signature,
  then reads every piece the loaders ask for in whole blocks and checks
  each block's hash before it hands the bytes on. A refused file stops the
  load with its reason (`sbin/foo: not signed: refused (release image)`),
  and RUN answers `NOT_A_PROGRAM`.
- **Shared libraries** are kept as one snapshot for all programs
  (`qos/kernel/linker.h`). A snapshot made from a checked file is marked
  checked. Programs of clearances 3 to 9 are read through `SignedFiles` too,
  in its lenient mode (`Need::LIBRARIES_IF_SIGNED`): their own file as it
  is, their libraries (every other file the load reads, wherever the
  search found it: next to the program, in `../lib`, `lib/` or a
  directory of `etc/libpaths`) checked when they are signed, nothing refused or
  printed; so a library is checked whoever loads it first (`sshd`, clearance
  5, loads `libcrypto.so` before `sudod`, clearance 2, uses it). A program of
  clearance 2 or lower that needs a library whose snapshot is unchecked
  anyway (it wasn't signed when it was loaded) is refused on a release
  image (`lib/libX.so: loaded unchecked by another program`), warned on a
  development one.
- **`sbin/update`** checks a module the same way before it installs it.

## The permission for a JIT compiler

A JIT compiler (V8 in Node) writes code and runs it in the same memory.
QOS gives no program pages that are writable and executable at once,
except one whose signature allows it (`qossign sign --allow-jit`,
`signed_file::WRITABLE_CODE`). The choices (the user's, 2026-12-25):

- **A permission of its own, in the signature:** not a clearance (Node stays
  with clearance 4 or 5 and gets nothing else), not a list of paths (files on
  FAT can be replaced by any program).
- **Really both at once.** Switching pages between writable and executable
  on page faults was considered: it needs a TLB shootdown, and protects
  little, since whoever can write to such a page gets it switched. What
  protects is which programs are signed for it.
- **A copy (`fork`) has it as its original,** its code pages included; what
  a program starts has it only if its own file is signed for it, checked
  again at every `execve`. (First: the program and its threads only. The
  user widened it, on the condition that a program that isn't signed for
  it can't get at it: Node starts Node this way.)
- **No leniency on a development image:** a signature that is missing or
  doesn't match gives no permission; the development key counts there.
- **`PROTECT_PAGES` stays as it was for every other program,** also making
  written pages executable in a program without threads.

How: QKernel reads the permission as it loads a program, in any clearance, and
gives it only when the program and all its libraries were checked
(`SignedFiles::allows_writable_code`, `Program::may_write_code`).
`PROTECT_PAGES` with `WRITABLE_CODE` then makes a range such memory
(`qos/kernel/writable_code.h`). Rights are only added, so it works with
threads without a shootdown. Pages that aren't there come zeroed when
first touched, 16 at a time, from the boot processor: V8 asks for 512MB
and uses about 1MB. 64-bit only.

**Linux programs:** the build signs `bin/linux` with the permission. It
checks the Linux program's own signature (`Src/user/linux/signatures.cpp`),
and before it runs one that isn't signed for it, it gives the permission
up for good (`programs::drop_jit`), so that program's code can't use
it. A program that has it is read block by block against its signature, its
loader too, and it can map no unsigned file privately, as code or as data
(`LD_PRELOAD` of an unsigned library is refused): data alone can lead
signed code astray, through the loader's relocations and constructors.
Reading an unsigned file (`read`) stays possible. A copy that starts a
program not signed for it gives up its own permission only; a program
with threads can't `execve` to one until they have ended (exit code 126).

What this doesn't do: whoever may run the signed Node can have it run any
script, so its JIT compiles what others wrote. The signature says that
Node is trusted to do that; `bin/linux` shares its address space with the
program and doesn't contain a hostile one. The permission gives no other
rights: the program stays with its clearance.

`tools/sign_release.sh` signs `bin/linux` a second time for this (it asks
for the passphrase again). Tests: `data/test/linux_jit` and `linux_nojit`
(`Src/user/linux/tests/jit.c`).

## The keys on the build machine: `tools/qossign`

A host tool in C++ with Monocypher, built like `qosfs`
(`cmake -S tools/qossign -B Output/qossign -G Ninja && cmake --build
Output/qossign`; `tools/build_lib.sh` builds it when it is missing).

    qossign keygen development|release KEYFILE    make a key (release: asks a passphrase twice)
    qossign public KEYFILE                        the key file line: "development <hex>"
    qossign sign [--allow-jit] KEYFILE FILE...    sign (or sign again) files in place
    qossign check [--release] KEYS FILE...        check files against a key file as QKernel does
    qossign strip FILE...                         remove a signature

- **Where:** `~/.config/qos/signing/development.key` and `release.key`
  (`QOS_SIGNING_KEYS=directory` for another place): outside `Output/`, so
  `./clean.sh` keeps them and images built before keep working.
- **The development key** is made by the first build that needs it, kept
  without a passphrase (mode 600): the seed and the public key.
- **The release key** is made only by hand (`qossign keygen release
  ~/.config/qos/signing/release.key`). Its seed is encrypted with
  XChaCha20-Poly1305 under a key from the passphrase with Argon2id (64MB,
  3 passes, a random salt); `qossign` asks for the passphrase on the
  terminal without echo (or reads the first line of its input when that
  isn't a terminal), once per run.
- **Builds** sign with the development key: `store_elf` (every module and
  program), and every library for programs as it is put into `lib/`
  (`put_libraries`: QOS's own and the ports', a signed copy in
  `Output/x86_64/libraries/signed/`, the ports' sysroot keeps the
  originals that programs link). And every program and module is
  checked again as it goes into an image (`image_put` and
  `make_survey_disk.sh`: `ensure_signed`): one not validly signed with a
  key the image trusts (a `.prt` built before signing existed, or signed
  with another key) is signed then, so no image gets an unsigned one
  without its code being built again. The ports' programs aren't signed:
  sign one by hand to run it with clearance 2.
- **A release image:** `QOS_RELEASE=1` for its builds (QKernel, `data`
  for the key file; the lists leave out `probe` and `probed`), then
  `tools/sign_release.sh IMAGE`: asks the passphrase once and signs every
  module (`mods/`), program (`bin/`, `sbin/`) and library (`lib/`) on the
  image with the release key, in place (`qosfs get`, sign, `qosfs put`
  with the file's flags and clearance). It refuses an image that has
  `mods/probe` or `sbin/probed`.
- **An update** for a machine: `qossign sign RELEASE_KEY Output/x86_64/NAME.prt`
  (or the development key for a development machine), then
  `update NAME.prt mods/NAME` there.

On QOS itself `signinfo FILE...` (`Src/user/signinfo/`, a package of its
own) says the same as `qossign check`, against the machine's own
`etc/trusted_keys`, with the key's id.

## The updater: `sbin/update`

A program of clearance 1 (`programs::CLEARANCE_MODULES`), started by
`mods/startup` as a daemon (`update --daemon`), listening on the local
socket `update` for anyone. Clearance 1 may change the files of `mods/`
(clearance 1), mark files as modules and nothing of clearance 0.

    update FILE mods/NAME

The client reads FILE (any file it can read) and sends it with the target
name; the daemon answers one line and the client prints it (exit code 0
when installed, 1 when refused). The daemon:

1. accepts only a target `mods/NAME` (a name the QOS format allows: up to
   12 characters, no `/`) or `QKernel` (below);
2. checks the signature against `etc/trusted_keys` (only while the key
   file is of clearance 0) as QKernel does: `release` keys always,
   `development` keys only when the key file lists one (a release image's
   key file doesn't), never an unsigned file;
3. writes it to `etc/update.new` (of clearance 1), marks it a module, reads it
   back and compares, then renames it over `mods/NAME` (the rename replaces
   the old file in one directory-table write; `mods/` must have room for a
   new name);
4. answers `installed mods/NAME (signed with a release key): used from the next boot`.

`update` also installs and removes a package's **system files on the QOS
volume** (`bin/`, `sbin/`, `lib/`, `etc/`; `mods/` and QKernel, whose own signature is checked as well) for `sudo pkg` (clearances 0 to
3): checked against the package's signed manifest instead of their own
signature (requests `package-file` and `package-remove`,
`Docs/Packages.md`, "System files").

QKernel installs modules only at boot, so a module installed this way
takes effect at the next boot (`sudo reboot` restarts the machine:
`sbin/reboot`, clearances 0-3, which flushes the disks first); until then the
running one stays.

### QKernel through the updater

    update FILE QKernel

replaces QKernel itself (the user's choice), used from the next restart
(`sudo reboot`, `sbin/reboot`):

1. the daemon checks the signature exactly as for a module (a release
   image: release keys only). **This is the only check of QKernel:** stage
   2 has no room for EdDSA, so the boot loads whatever QKernel is on the
   disk;
2. it hands the content, without the signature's table and trailer, to
   `fs::replace_kernel` (clearances 0 and 1 only: a program of another clearance
   calling it is ended by QKernel's export check). Stage 2 loads QKernel
   whole by its size, so the file on the disk is exactly the image the
   build made;
3. `fs` (`QosFs::replace_core`) writes it into a free run of the QOS
   volume, flushes the disk, reads the run back and compares, and only
   then switches QKernel's entry in the root table (first sector and
   size: one sector write) and flushes again. A cut before the switch
   leaves the old QKernel, after it the new one, each whole; the old
   run is free from then on. `fs`'s write lock is held throughout, so no
   other file takes the run meanwhile;
4. answers `installed QKernel (signed with a release key): QKernel
   replaced: restart to use it`.

Refused, with the reason, for an image that is empty or over 1MB (what
stage 2 loads; the `.bss` end below 2MB was checked when it was linked,
`qkernel.ld`), without a free run that big, when QOS was booted from
memory (memdisk: nothing is written) and in the FAT test mode. QCore and
QCore2 are never replaced: the boot code finds them by their sectors.

**No fallback:** there is one QKernel. A validly signed QKernel that
doesn't boot (a broken build, a machine it doesn't support) leaves the
machine without a working system; the install CD recovers it (it
writes the whole QOS volume).

Tested in QEMU (64-bit, a copy of `Output/qos64.img` under
`Output/ports/kernel-update/`): a QKernel with a changed boot line
signed with the development key and `update etc/qk.sig QKernel` from
`bin/sh` (clearance 4): QKernel's first sector moved (12932 to 14846,
`qosfs ls`), `qosfs check` passes, the next boot prints the changed
line; one byte changed after signing: refused, the image differs only
in `etc/motd.txt` (`bin/motd`); a call of `fs::replace_kernel` from
clearance 4: ended; booted with `--memdisk`: refused, the image unchanged.

## No raw disk access on release images (the user's choice)

The module `probe` gives clearances 0 to 2 raw disk access (`disk_read`,
`disk_write`, `disk_write_boot`, `disk_flush`: `tools/flash_parts.sh`,
`tools/probe.py`); raw writes pass by the files' clearances and can rewrite
anything, the key file, QKernel and the modules included. So `probe`
and its daemon `sbin/probed` exist only on development images:

- a release build leaves them out (`MODULES`, `PROGRAMS` and
  `DAEMON_PROGRAMS` without them when `QOS_RELEASE=1`, `tools/build_lib.sh`);
  `mods/startup` copes with a missing `sbin/probed` ("No sbin/probed");
- `qossign` never signs a file named `probe` or `probed` (any directory,
  any extension) with a release key, and `tools/sign_release.sh` refuses
  an image that has either, so a release-signed `probe` can't exist; a
  release QKernel refuses an unsigned or development-signed one anyway.

Nothing else needs `mods/probe` at boot; the test program `grouptest`,
which imports it, doesn't start without it.

### The installer on release images

The install CD's `sbin/installer` (`tools/make_survey_disk.sh ISO=...
INSTALL=1`) writes QOS's volume onto a disk raw, sector 0 included, but
without `probe`: `ata` has three exports for it, `raw_read`,
`raw_write` and `raw_flush` (`qos/modules/ata.h`, `Docs/Modules.md`),
which

- work only while QOS runs from a disk in memory (memdisk, what the CD
  boots) and only on a disk `ata::allow_writes` unlocked: a QOS running
  from its own disk refuses them always, so on an installed machine
  nothing reaches QOS's own sectors through them. Booting a CD of one's
  own already means control of the machine and its disks;
- are for clearances 0 and 1 only (QKernel's export check: a program of
  clearance 2 or higher is ended at the call).

So the installer runs with clearance 1: `make_survey_disk.sh` puts it and the
script `sbin/survey` (`sbin/setup` with `INSTALL=ask`) with clearance 1 when `INSTALL` is set (2 otherwise),
and `mods/startup` runs `sbin/survey` (with `bin/sh`) with its file's clearance,
1 or 2 (a file of clearance 0 runs in 1; a higher clearance isn't run). What the
script starts runs with clearance 1 too (but `sbin/sudokey`, started with
`place clearance 2`, so `etc/sudo_allow` stays of clearance 2: `Docs/Sudo.md`), so
`bin/sh`, `sbin/installer`,
`sbin/sudokey`, `sbin/dmesg`, the `bin/` programs of the survey and their
libraries must be signed: `tools/sign_release.sh` signs everything in
`bin/`, `sbin/` and `lib/` of the release image, and with
`QOS_RELEASE=1` `make_survey_disk.sh` puts `sbin/installer` and
`sbin/dmesg` (which aren't on the image) signed with the release key (it
asks the passphrase). A release install CD:

    QOS_64=1 QOS_RELEASE=1 ./build.sh kernel data ...   # the release image
    tools/sign_release.sh Output/qos64.img
    QOS_RELEASE=1 ISO=install.iso INSTALL=1 tools/make_survey_disk.sh

(`QOS_IMAGE=path` starts from another image than the build's.)
`make_survey_disk.sh` copes with an image without `sbin/probed`.

Tested in QEMU (64-bit, `Output/ports/rawinstall/`, one blank 1GB disk on
AHCI, `PAUSE=0`): a development CD installs as before and the disk
boots; a release CD made from a copy of `Output/qos64.img` with a release
QKernel, a test release key's `etc/trusted_keys`, no `mods/probe` and
`sbin/probed`, signed by `sign_release.sh` (`QOS_SIGNING_KEYS=` a test
key directory), boots as a release image, runs the survey, `sudokey` and
the installer with clearance 1 with no file refused, installs (`etc/sudo_allow`
of clearance 2), and the installed disk boots as a release image (`sudod`
runs); `readelf -d` of the installer lists no `probe`. On a QOS booted
from its own disk, `data/test/grouptest raw 2` with clearance 1 gets
`NOT_FROM_MEMORY` for `raw_read`, `raw_write` and `raw_flush` (the disk
unchanged by md5, `allow_writes` called first), and with clearance 2 is ended
at `raw_read`.

## What is not protected

- **QKernel, stage 1, stage 2 and the boot sector** aren't checked at
  boot: stage 2 has room for loading one more file, not for EdDSA
  (Monocypher's check alone is several KB). Whoever can write them
  controls everything after. `sbin/update` checks a QKernel's signature
  before it installs it, the only check it gets.
- **Raw disk access on a development image** (`probe`, above), and
  `ata`'s raw exports for clearances 0-1 while QOS runs from a disk in memory
  (the installer, above). Clearance 3's
  partition tools (`fdisk`, `mkfs`) can't reach QOS's own sectors: `fs`
  claims the root's range (sectors 0 to 65535 of the boot disk) through
  `ata::claim`, and `ata` refuses every table change that would put a
  partition or a table sector there, a GPT on QOS's disk included (checked
  in QEMU on a bare image, where no partition entry covers the QOS volume:
  `fdisk 0 add 1 ...`, `add 2048 ...` and `new gpt` refused, `new mbr`
  allowed with QOS's boot code kept, `add free` starting at 65536, the
  volume unchanged); `mkfs` formats only partitions.
- **What checked programs read:** scripts (`sbin/survey`, run by `bin/sh`
  with its file's clearance, 1 or 2), configuration files (`etc/*.conf`), Linux programs that
  `bin/linux` loads itself, code a program maps on its own.
- **Programs with clearances 3 to 9,** by design.
- **Old versions:** a module signed earlier stays valid; there is no
  version or rollback check. Revoking a key means a new key file, which
  only clearance 0 (that is: the build) can write.
- **A development image** checks, but loads anything.
