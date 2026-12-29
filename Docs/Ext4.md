# ext4

ext4 in the module `fs`, next to FAT (`Docs/Fat32.md`): built, reading a volume (steps 1 and 2 below). The rest is a plan. The format, explained and with structures to compare with: `/opt/git/ext4explore` on the build machine (`ext4-from-the-basics.md`, `writing-ext4.md`), from the Linux kernel's ext4 documentation.

## Using it

A partition with ext4 is mounted when it is named, as other partitions are (`Docs/PartitionedDisk.md`, "More volumes"): `sbin/mount NAME guid GUID`, or a line in `etc/mounts.conf`. It is always read-only, asked for or not; `mount` shows it so, and every change is refused.

| | |
|---|---|
| Names | bytes; upper and lower case differ (not on FAT) |
| Executable | any of the mode's `x` bits; other modes and owners aren't looked at: every file is in group 9, as on FAT, and none is a module |
| Links | shown as links (`fs::Type::LINK`), `fs::target` gives where they lead; a path through one isn't followed yet |
| Devices, FIFOs, sockets | shown, not readable |
| Files of 4GB - 1 and more | shown with size `fs::NO_SIZE`, not readable: `fs`'s sizes and offsets are 32 bits |
| Times | the modification time, past 2038 too (up to 2106, `fs::modified`'s 32 bits) |

Not mounted, with a `MountResult` that says why:

- `NOT_SUPPORTED`: ext2 and ext3 (no extents), and incompatible features the reader doesn't know: inline data, encryption, `meta_bg`, names without case, large extended attributes, ...
- `NEEDS_RECOVERY`: not unmounted cleanly; its newest changes are only in the journal (step 3)
- `DAMAGED`: a wrong checksum or an impossible layout, or bigger than its partition

A single damaged directory or inode doesn't stop the mount: what needs it fails. A file whose inode can't be read stays in its directory's listing, with size `NO_SIZE`.

## How it is built

| File (`Src/modules/fs/`) | |
|---|---|
| `ext4/ext4_structures.h` | the structures on the disk |
| `ext4/ext4_checksums.h` | CRC-32C of superblock, group descriptors, inodes, extent and directory blocks (hash index blocks too); checked at every read when the volume has them |
| `ext4/ext4_volume.h` | the reader: inodes, extent trees (holes and reserved blocks read as zeros), directories from start to end |
| `layers/ext4_layer.h` | the volume as a layer of `fs` |
| `opened_volumes.h` | a partition's volume with its layer, whichever file system: `volume_mounts.cpp` knows none of them |

The first three need nothing from QOS but `qos/storage/block_device.h`, so they are tested on the host. Metadata is read a sector at a time, because `ata` caches only reads of one sector (4KB at once: 5.2 s for a directory of 1500 files, now 0.25 s, of which about 0.13 s is `ssh`); whole blocks of files go straight to the caller. A listing goes on from where the last one was, for one directory at a time.

## Tests

- `tools/tests/ext4_images.sh` (host, about 15 s; needs e2fsprogs, not root): images made by `mke2fs -d` and compared with the directory they were made from: blocks of 1, 2, 4 and 64KB, short descriptors and inodes, a stored seed, no or old checksums, no journal, many groups, hashed directories, reserved blocks, a time past 2038; the volumes to refuse; and 100 times a few bytes damaged, read with the sanitizers on.
- QEMU (`Output/ports/ext4`, 2026-12-29, 64-bit, 2 and 4 processors): mounted from `etc/mounts.conf` and by `mount`, files and listings the same as the originals, four readers at once, a program run from it, every change refused, unmounted while read (the reader gets an error), the disk unchanged afterwards. FAT the same as before (`fattest directories`, `grow`, `fsck.fat`).

## What comes next

3. **Replaying the journal**, for volumes not unmounted cleanly; read-only, the replayed blocks stay in memory.
4. **Links followed on a path, and real metadata:** inode numbers, owners, modes and times through an export of their own (`fs::Entry` has no room), used by libposix and `bin/linux`. `chown` and `chmod` must then be real on ext4, not accepted silently as on FAT.
5. **Transactions and the journal written:** a change collected in memory, then file data, log, flush, commit, flush, in place. Before the other writing, so all of that is safe against a cut from the start.
6. **Writing:** allocation (bitmaps not made yet too), create, write, extent trees that grow, directories that grow, truncate, remove and rename (revoke records, the orphan list), owners, modes and links. Tests: `e2fsck -fn` clean, Linux reads it back, cut off at every write and replayed.
7. **Hashed directories** used for looking up, and kept when writing.
8. **Speed** (lookups remembered, as FAT's) and perhaps an ext4 `mkfs`.

On the way: `locks.cpp` compares paths in lower case, so on ext4 locks on `a` and `A` are one.

Open, the user's choices:

- **Owners.** (a) kept and shown, QOS's groups decide who may do what; (b) mapped onto QOS's groups: a disk made elsewhere can then claim a privileged one; (c) Linux's rules, which needs users, so logins first.
- **Files of 4GB and more:** 64-bit sizes and offsets through all of `fs`, its layers and the programs, or the limit kept.
- **What it is for:** reading Linux's disks (up to step 4), or in place of FAT32 on `/data` (all of it; then `disk.cpp` must look for ext4 there too).
