# ext4

ext4 in the module `fs`, next to FAT (`Docs/Fat32.md`): built, reading and writing a volume, and replaying its journal after a cut. What is a plan is at the end. The format, explained and with structures to compare with: `/opt/git/ext4explore` on the build machine (`ext4-from-the-basics.md`, `writing-ext4.md`), from the Linux kernel's ext4 documentation.

## Using it

A partition with ext4 is mounted when it is named, as other partitions are (`Docs/PartitionedDisk.md`, "More volumes"): `sbin/mount NAME guid GUID`, or a line in `etc/mounts.conf`. It can be written unless `read-only` is asked for, or it is one QOS can only read (below): then fs says why at the mount, `mount` shows it so, and every change is refused.

| | |
|---|---|
| Names | bytes; upper and lower case differ (not on FAT) |
| Executable | `fs::EXECUTABLE`: the asking program may run it by its mode. Every file is with clearance 9, as on FAT, and none is a module |
| New files | mode 644, directories 755 (libposix and `bin/linux` then give them the program's mode, less its umask); owner and group the user's whose program makes them (root's for modules), in a set-group directory that one's group; `fs::EXECUTABLE` sets and clears the `x` bits (for whoever may read the file), only for its owner |
| Mode and owners | kept and shown (`ls -l`, `stat`; `fs::ownership`), and changed by `chmod` and `chown` of libposix and `bin/linux` (`fs::set_ownership`), by Unix's rules: clearance 0 to 3 anything, the owner the mode, and the group to one of the owner's |
| Who may do what | Linux's rules, by the mode, for the program's user and groups: the owner's bits, else the group's, else the others'; `x` on every directory on the way; `w` and `x` on a directory to make, remove and rename in it, in a sticky one only one's own. **Clearance 0 to 3 gets past them, uid 0 as such doesn't** ("Enforcing modes") |
| Links | shown as links (`fs::Type::LINK`), `fs::target` gives where they lead; followed on a path and at its end (`Layer::link_on`, by `links::Followed`: at most 8 in a row, a target from the root is QOS's root), as far as the asker may go through the directories; made by `fs::make_link` (`ln -s`, libposix's `symlink`) by who may write in the directory, no `sudo`; removed and renamed as themselves |
| Devices, FIFOs, sockets | shown, not readable; removed and renamed |
| Free room | all of it: the blocks Linux reserves for root are used too |
| Big files | sizes and offsets are 64 bits, in `fs`'s interface too (`Docs/Modules.md`): read, written and grown past 4GB. A write past a file's end fills the gap with zeros, as everywhere in libposix: no holes are made (holes there are read as zeros, and filled when written) |
| Times | the modification time, past 2038 too (up to 2106, `fs::modified`'s 32 bits) |

Not mounted, with a `MountResult` that says why:

- `NOT_SUPPORTED`: ext2 and ext3 (no extents), and incompatible features the reader doesn't know: inline data, encryption, `meta_bg`, names without case, large extended attributes, ...
- `NEEDS_RECOVERY`: cut off in the middle of a commit, and its journal isn't replayed: at a mount with `read-only`, which writes nothing (mount it once without), when something in the journal is damaged or of a kind fs doesn't know (fast commits), or when the disk can't be written. `e2fsck` or a mount by Linux mends it
- `DAMAGED`: a wrong checksum or an impossible layout, or bigger than its partition

Mounted, but only to be read:

- features QOS can't write: `gdt_csum`/`uninit_bg`, `bigalloc`, quota, project, verity, `sparse_super2`, a journal with fast or asynchronous commits or on another device
- errors noted on it, or (without a journal) not unmounted
- deleted files still to be cleared (the orphan list), which Linux does when it mounts it
- a disk that can't be written

Files marked unchangeable or append-only (`chattr +i`, `+a`) aren't changed.

A single damaged directory or inode doesn't stop the mount: what needs it fails. A file whose inode can't be read stays in its directory's listing, with size `NO_SIZE`.

## How it is built

| File (`Src/modules/fs/`) | |
|---|---|
| `ext4/ext4_structures.h` | the structures on the disk; `view_of` reads or changes one where it is in a block, `record_of` copies one (a record that can be shorter than its struct, a value that outlives the block) |
| `ext4/ext4_checksums.h` | CRC-32C of superblock, group descriptors, inodes, extent and directory blocks (hash index blocks too); checked at every read when the volume has them. With the `crc32` instruction where the processor has it (SSE4.2; not the E-350), else by tables, 8 bytes at a time |
| `ext4/ext4_bits.h` | the bitmaps of free blocks and inodes, 64 bits at a time |
| `ext4/ext4_reader.h` | reading: inodes, extent trees (holes and reserved blocks read as zeros), directories, by their hash index where they have one |
| `ext4/ext4_hash.h` | the hashes of names in such an index (half-MD4, TEA, the old one) |
| `ext4/ext4_device.h` | the partition, in sectors and in the volume's blocks |
| `ext4/ext4_volume.h` | the volume opened, its running transaction, the commit |
| `ext4/ext4_journal.h` | the journal (jbd2's): written (`ext4_journal.cpp`) and replayed (`ext4_replay.cpp`) |
| `ext4/ext4_change.h` | one change: the operations (`ext4_change.cpp`), free blocks and inodes (`ext4_allocation.cpp`), a file's blocks (`ext4_file_blocks.cpp`), entries (`ext4_directories.cpp`) |
| `shared_lock.h` | a lock for many readers or one changer |
| `layers/ext4_layer.h` | the volume as a layer of `fs`: one change at a time, the late commit |
| `opened_volumes.h` | a partition's volume with its layer, whichever file system: `volume_mounts.cpp` knows none of them |

`ext4/` and `shared_lock.h` need nothing from QOS, so they are tested on the host. Metadata is read a sector at a time, because `ata` caches only reads of one sector (4KB at once: 5.2 s for a directory of 1500 files, now 0.25 s, of which about 0.13 s is `ssh`); whole blocks of files go straight to the caller. A listing goes on from where the last one was, for one directory at a time.

### Writing

- **A change is all or nothing.** `Change` keeps the metadata it changes to itself, over what the volume has. Only when everything went well does `finish()` add it to the volume's *running transaction*: changed blocks in memory, by number, which every reader looks in before the disk. A change that fails (no room, a damaged block) leaves nothing behind.
- **A file's contents are written at once**, in place: into blocks nothing on the disk refers to yet, or over what they replace. So a cut can leave a file that was being overwritten partly new, as on Linux (`data=ordered`).
- **A commit** puts the running transaction on the disk: about a second after its first change (`uptime::in_background`, on the boot processor; it only tries the lock, so after two seconds the next change does it), at the unmount, at `fs::commit_all()` (`reboot`, `probe::restart`), when it reaches 4MB or what the journal holds, and when only blocks it freed would give a change room. In this order, a flush after each: the volume marked as in use (the first time only); the changed blocks in the journal, with the files' contents before them; the commit block; the blocks in place; the journal emptied. A cut before the commit block leaves the volume as it was at the commit before; after it, the replay gives all of it.
- **The journal holds one transaction at most** and is empty between commits. So replaying never brings back anything old: no revoke records, nothing to clear up in the log. The cost is four flushes per commit, once a second while something is being written.
- **Blocks freed are used again only after the commit**: before it, a cut would find the old file with another one's contents.
- **Without a journal** the blocks go in place at the commit, and the volume is marked as not unmounted until it is: a cut may need `e2fsck`.
- **If the disk fails** the volume takes no more changes (fs says so once); what was changed since the last commit can still be read, and is tried once more at the unmount.
- **Extent trees** are read whole, changed as a list and stored again, packed; only blocks that differ count as changed. A file in very many pieces is slow to write to.
- **Directories** of more than one block get a hash index when the volume has them (`dir_index`), as on Linux; one Linux made without an index keeps none.
- **Locks:** a change, or a commit, is alone (`Ext4Layer::change_lock_`); readers share `Volume::lock()`, each for one call, and wait only while a finished change is added.

### After a cut

A volume that wasn't unmounted is put right at its next mount (not a read-only one), before anything else is read from it: `Volume::recover()`. fs then says "it was cut off: its journal replayed".

1. The journal is read from its start: a transaction counts only with its commit block. Each block's last version counts, unless that or a later transaction revoked it.
2. Those blocks are written in place, each checked against its checksum first where the journal has them. A block that is wrong although its transaction was committed is damage: the volume is refused, the journal left for `e2fsck`.
3. The superblock's numbers of free blocks and inodes are counted again from the groups: Linux doesn't keep them up in its journal.
4. After a flush the journal is marked empty, and then the volume as in good order. A cut before that only means that all of it is done again.

Cut off between two commits, the journal is empty: then only steps 3 and 4 are done, and fs says nothing about it.

It replays what Linux left behind too. Such a volume can still be read-only afterwards, when Linux had deleted files not yet cleared (the orphan list); QOS's own never has them.

`fsync` in libposix does nothing, on ext4 neither: what a program wrote is safe after about a second, two at most while something keeps writing.

## Tests

- `tools/tests/ext4_images.sh` (host, about 15 s; needs e2fsprogs, not root): images made by `mke2fs -d` and compared with the directory they were made from: blocks of 1, 2, 4 and 64KB, short descriptors and inodes, a stored seed, no or old checksums, no journal, many groups, hashed directories, reserved blocks, a time past 2038; the volumes to refuse; and 100 times a few bytes damaged, read with the sanitizers on.
- `tools/tests/ext4_changes.sh` (host, about 30 s): changes at random (files, directories and links made, written, cut, renamed, removed, ...), the same made to a model in memory, on 15 kinds of volume; compared with the model, checked with `e2fsck -fn`, and read back with `debugfs`. The disk as a power cut could leave it, 300 times: everything up to a flush there and any of the writes after it, the journal replayed by `e2fsck`, and every file as at the commit before or after; the same replayed by fs, itself cut off twice while it does. Journals `debugfs` wrote replayed by fs and by `e2fsck`, with the same blocks after it, and damaged ones refused without a crash. Directories of 4000 and 5000 long names (an index of two levels), files in 1500 pieces, a volume filled twice, a disk that fails, changes to damaged volumes. That the tests notice was tried by leaving out each flush, the marks, the waiting for freed blocks, and by wrong checksums and hashes.
- QEMU, writing (2026-12-29, 64-bit, 4 and 2 processors): programs copying, renaming and removing, `fattest directories`, `fattest grow` four at a time, `fatbench` (faster than FAT32 for writing, slower for creating and removing many small files, still thousands a second); a volume filled to the last block twice (`fattest fill`); QEMU killed 18 times, nearly all while writing, `e2fsck` found nothing wrong; unmounted, the volume is as clean as Linux leaves it; a file written right before `reboot` is there.
- Past 4GB (`fattest big FILE`, 2026-12-29): a sparse file of 5GB made on the build machine, written across 4GB, past it and at its end, cut and made longer, through `fs`, libposix and a static Linux program; the start of the file unchanged, `e2fsck` clean, `debugfs` reads the same. On FAT32 a file ends at 4GB - 1.
- Links (2026-12-30, QEMU, 64-bit): made with `ln -s` in clearance 5, relative, from the root, through each other and leading to themselves; read, written and listed through them, removed, there after a restart; refused in another user's directory; `e2fsck` clean.
- Not tested: a real disk, a volume written by QOS mounted by Linux itself (only `e2fsck` and `debugfs`), Linux programs (`bin/linux`) on it, volumes over some 100MB.
- QEMU, reading (`Output/ports/ext4`, 2026-12-29, 64-bit, 2 and 4 processors): mounted from `etc/mounts.conf` and by `mount`, files and listings the same as the originals, four readers at once, a program run from it, every change refused, unmounted while read (the reader gets an error), the disk unchanged afterwards. FAT the same as before (`fattest directories`, `grow`, `fsck.fat`).

## Making a volume

`sbin/mkfs -t ext4 DISK PARTITION [LABEL]` (`Src/user/mkfs/ext4_format.h`, on fs's own structures and checksums; the user's choice, 2026-12-30: for the installer, `Docs/Installer.md`). One kind of volume for every size, 16MB to 2TB: blocks of 4KB, groups of 128MB with 8192 inodes each, inodes of 256 bytes, extents, 64-bit numbers, checksums, a journal of 4MB (under 128MB), 16MB (under 1GB) or 64MB.

- **What isn't written:** the inode tables of all groups but the first. Their descriptors say that no inode in them was ever used, which fs and Linux go by; Linux clears them in the background once it has the volume.
- **No flexible groups:** each group has its own bitmaps and table, which is simpler and costs some speed on spinning disks.
- **Cut off halfway:** the first block is cleared first and written last, so there is no volume until everything else is there.

Test: `tools/tests/ext4_format.sh` (host): 24 sizes on top of old contents, among them the ends of groups, 200GB and 2TB, each clean for `e2fsck -fn`; the smaller ones changed at random by fs afterwards and checked again.

## What comes next

1. **The rest of the metadata:** inode numbers and times set by programs. Hard links.
2. **`fsync`** that commits.
3. **Speed** (lookups remembered, as FAT's; room set aside for a file that grows).
4. **Clearing the orphan list** of a volume Linux was cut off on.

On the way: `locks.cpp` compares paths in lower case, so on ext4 locks on `a` and `A` are one.

### Enforcing modes

`ext4/ext4_access.cpp` has the rules, `Ext4Layer` asks them in every call, for changes in the same step as the change.

- **Who gets past: clearance 0 to 3** (`sudo`, daemons, modules), the user's choice of 2026-12-30, over uid 0 as on Linux: `sshd` has uid 0 with clearance 5 and `sbin/wayland` with 4, and a hole in them shouldn't open everybody's files. For them files of uid 0 are their own, no more. Nobody runs a file without any `x` bit.
- **fs has no open files:** every read and write names the path. So the owner may always read and write a file's contents, whatever its mode, as NFS servers do it: git makes its files with mode 444 and then fills them. Opening is where the mode counts, and the opener asks: `fs::access`, in libposix's `open` (`bin/linux` with it) and the runtime's `File`. It protects nobody less: the owner may `chmod` it anyway. Other differences from Linux: a mode taken away counts at once, also for files that are open, and running a file takes `r` besides `x`.
- **A refusal** is `false` or `fs::FAILED`, as if nothing were there; `fs::access(path, 0)` tells the two apart (libposix's `EACCES` and `ENOENT`).
- FAT and the QOS volume go by clearances, as before. A raw disk (`ata`) isn't covered: that is for the clearances that get past anyway.

Tests: `tools/tests/run.sh access`; in QOS `data/test/usertest DIRECTORY CLOSED OPEN_TO_ALL` as a user (the comment at its top).

Open, the user's choices:

- **Owners: (c), the user's choice of 2026-12-30** ("Enforcing modes"). There were: (a) kept and shown, QOS's clearances decide who may do what; (b) mapped onto QOS's clearances: a disk made elsewhere can then claim a privileged one; (c) Linux's rules (there are users now).
- **What it is for:** reading and writing Linux's disks, or in place of FAT32 on `/data` (then `disk.cpp` must look for ext4 there too).
