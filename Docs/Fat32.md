# FAT32

FAT32 in the module `fs`, next to FAT16 (`Docs/Fat16.md`) and kept apart from it: `Src/modules/fs/fat/fat32.h` and `fat32.cpp` (namespace `fs::fat32`) are FAT32 only, `fat16.h`/`fat16.cpp` FAT16 only. What the two share is format-independent and lives once, in `fat_entries.h`/`fat_entries.cpp` (namespace `fs::fat`): the 32-byte directory entry, long names (VFAT), 8.3 names, and `EntryCollector`, which turns a directory's slots into the entries `fs` shows. `fs` uses either kind through `fat::Volume` (`fat_volume.h`). The reference is Microsoft's FAT specification (fatgen103).

## What makes it FAT32

| | FAT16 (`fat16.cpp`) | FAT32 (`fat32.cpp`) |
|---|---|---|
| Which | 4085–65524 clusters | 65525 clusters or more (the count decides, nothing else); the BPB has `BPB_RootEntCnt` 0 and `BPB_FATSz16` 0 |
| Boot sector | BPB with the FAT12/16 extension (62 bytes) | BPB with the FAT32 extension (90 bytes): `BPB_FATSz32`, `BPB_ExtFlags`, `BPB_FSVer` (0), `BPB_RootClus`, `BPB_FSInfo`, `BPB_BkBootSec` |
| FAT entries | 16 bits; `0xFFF8`–`0xFFFF` end a chain | 32 bits of which the low 28 count; `0x0FFFFFF8`–`0x0FFFFFFF` end a chain; the high 4 bits are reserved and kept when an entry is written |
| Root directory | a fixed area after the FATs, a fixed number of entries: `create` fails when it is full | a cluster chain from `BPB_RootClus`, like any directory: it grows by a cluster when full |
| First cluster of a file | `DIR_FstClusLO` (the field at offset 20 is ignored: OS/2 kept extended attributes there) | `DIR_FstClusHI` and `DIR_FstClusLO` (`EntryCollector{true}` combines them; `update_entry` writes both) |
| FAT copies | every copy written, the first read | mirrored (the usual case): the first read, every copy written; `BPB_ExtFlags` bit 7 set: only the active copy (bits 0–3) read and written |
| Free space | found by scanning the FAT | the same, starting at the FSInfo sector's next free cluster; its free count is set to unknown (`0xFFFFFFFF`) before the first change to the FAT of a session, which the specification allows: it is never wrong, and Linux and Windows count again. `fs::space` (`df`) counts once, 32KB of the FAT at a time, and `set_cluster` keeps that count from then on: sector by sector, every time, took 6.8 s for 111GB |

`check_boot_sector` refuses: no `55 AA` or jump; sectors other than 512 bytes; a FAT16-style BPB (`OTHER_KIND`); sectors per cluster not a power of two or more than 32KB per cluster, no reserved sectors, no FATs, no FAT size, `BPB_FSVer` not 0, a bad media byte, an active FAT beyond the copies (`BAD_FIELD`); fewer than 65525 clusters (`OTHER_KIND`); more than fit 28 bits, a FAT too small for every cluster, a root cluster outside the data (`BAD_FIELD`); a volume bigger than its disk or partition (`PAST_THE_END`). The FSInfo sector is used only if its signatures are right.

Everything else is as on FAT16, and deliberately the same: the write order (data, then the FAT, the directory entry's size last), one write at a time under `write_lock_`, reads without a lock, long names written where a name doesn't fit 8.3 (below, "Long names").

## Finding a volume

`fs` (`find_fat_volume` in `disk.cpp`) goes through every disk but the boot disk, using what `ata` found (`Docs/Partitions.md`): the whole disk if it has no partition table, else each partition, MBR or GPT, in order. At each it tries `fat16::Volume::open`, then `fat32::Volume::open`; the first that opens and has a directory `mods` (QOS's modules: QKernel loads them through `fs`, so no other volume could serve; other FAT partitions are mounted only when named, `Docs/PartitionedDisk.md`, "More volumes") serves every path from then on, as for FAT16 (`Docs/Fat16.md`, "Serving from it"): `fs: files from FAT32 on disk 1, partition at sector 2048, label QOSGPT32, 82580 clusters of 512 bytes`. A GPT "Microsoft basic data" partition with FAT32 (as Windows and Ubuntu make one) is found like any other.

## mkfs

`sbin/mkfs DISK PARTITION [LABEL]` (`Src/user/mkfs/`, `Docs/UserPrograms.md`) makes a new, empty FAT32 volume on a partition, written from the specification (fatgen103), not from another formatter. The layout (`fat32_format.h/.cpp`, plain C++, host-tested):

- Sectors per cluster by the partition's size, as `tools/make_data_disk.sh` chooses: 64 (32KB) from 8GB, 8 (4KB) from 512MB, else 1. Fewer than 65525 clusters is refused (it would be FAT16: about 33MB at least), as are more than 2^32 - 1 sectors (2TB) or 0x0FFFFFF5 clusters.
- 32 reserved sectors, a few more if needed so the data area starts on a cluster boundary (relative to the partition, which `fdisk` starts on 1MB). The FAT size: an entry for every cluster the volume could have without its FATs, rounded up to sectors, so never too small and at most a few sectors too big. Two FATs, mirrored (`BPB_ExtFlags` 0).
- The boot sector: `EB 58 90`, OEM name `QOS`, 512 bytes per sector, media `0xF8`, 63 sectors per track and 255 heads, hidden sectors = the partition's first sector, `BPB_RootClus` 2, `BPB_FSInfo` 1, `BPB_BkBootSec` 6, drive `0x80`, extended signature `0x29`, a random volume ID (`randomness`), the label (or `NO NAME`), `FAT32   `, boot code that halts, `55 AA`. FSInfo at 1 (free count: every cluster but the root's, next free 3) with its copy at 7, the boot sector's copy at 6.
- FAT entries 0 (`0x0FFFFFF8`), 1 (end of chain with the clean and no-error bits) and 2 (the root directory, one cluster, end of chain); the root cluster cleared, with a volume label entry if there is a label (upper case; letters, digits, space and `` !#$%&'()-@^_`{}~ ``, at most 11).
- The order (`fat32_format::writes`): the FATs cleared, their first sectors, the root cluster, the reserved sectors, FSInfo and the copies, the boot sector last, so a volume cut off midway isn't taken for one.

`mkfs` writes through `ata::write_volume` (clearances 0-3, bounded by the partition, refused for the root's and a mounted one), the zeros 1MB a call with the progress in tenths, then `ata::finish_volume` flushes and publishes `VOLUME_WRITTEN`: on the boot disk, `fs` mounts a data partition that wasn't mounted at once (`Docs/Partitions.md`, "Writing tables").

Tests: `tools/tests/fat32_format.sh` (host; needs dosfstools and mtools, else it says so): `mkfs_image` writes the same sectors in the same order into sparse images: 40MB (clusters of 1 sector), 650MB (8), 9GB (64), each clean for `fsck.fat -n`; 30MB refused; a partition of an MBR made by the partition editor, clean for `fsck.fat -n`, its label read by `mlabel`, a file copied there and back with mtools. In QEMU: `mkfs` on a GPT partition of a blank disk and on the bare QOS disk's new MBR partition (`Docs/Partitions.md`, Tests); `fsck.fat -n` clean on the host.

## Tests

`tools/make_fat32.sh` makes the images (sparse; the test files are FAT16's, `tools/fat_test_files.sh`, contents included):

| Image | |
|---|---|
| `Output/fat32.img` | 40MB, no partitions, clusters of 512 bytes |
| `Output/fat32_mbr.img` | an MBR, one partition of type `0x0C` from sector 2048 |
| `Output/fat32_gpt.img` | a GPT, one "Microsoft basic data" partition from sector 2048 |
| `Output/qos_fat32.img` | 160MB, clusters of 2KB, QOS's own files and the test files |
| `Output/qos_fat32_small.img` | about 34MB, clusters of 512 bytes, about 100KB free (for `fattest fill`) |

Results (QEMU, `FAT=image ./run.sh`, `data/test/fattest` from a temporary line in `mods/startup`, which the image must contain: build it before making the images):

- `qos_fat32.img`: QOS boots with its modules and programs from FAT32; `fattest`: 93 checks, 0 failed (the same as on `qos_fat16.img`). Afterwards `fsck.fat -n` finds the volume consistent (both FATs equal, no lost or shared clusters); its only remark is the free count set to unknown ("Free cluster summary uninitialized"), which `fsck.fat -a` fills in.
- `qos_fat32_small.img`: `fattest fill fill.bin`: 101888 bytes until full, 8 checks, 0 failed (filled, removed, filled again to the same size); `fsck.fat` agrees it is full.
- `fat32.img`, `fat32_mbr.img`, `fat32_gpt.img`: found on the whole disk, in the MBR partition and in the GPT partition. (Before the test mode needed `mods`; they hold only the test files, so now they aren't taken: mount their partition by name to read them.)
- FAT16 after the split: `fattest` 93 checks, 0 failed on `qos_fat16.img`, `fattest fill` 8 checks on `qos_fat16_small.img`, `fsck.fat` clean.

Writing goes through the disk log, so `fattest` takes several minutes with the
log on COM1.

## Directories

`fs::make_directory(path)` (`Volume::make_directory`, FAT16 and FAT32
alike; libposix's `mkdir`): a free cluster gets `.` (the directory's own
first cluster) and `..` (its parent's, 0 for the root) in its first
sector and zeros after them (`fat::new_directory_start`), is written,
then marked the end of its chain in the FAT, then the entry goes into
the parent (`place`, as for a file: 8.3 where the name fits, else a long
name and an alias; `ATTR_DIRECTORY`, size 0); if that fails the cluster
is freed again. Cut short, at most a cluster stays taken that no entry
owns. It grows like any directory, by clusters of zeros. `remove` takes
an empty directory too (2026-12-20, `rmdir`: nothing in it but `.` and
`..`, `Volume::is_empty`), as a file: its entry deleted, its clusters
freed; FAT16 the same. Renaming one (2026-12-24)
moves it with what is in it and points its `..` at the new parent: not into
itself or a directory inside it, over an empty directory only.

Checked (2026-12-09, QEMU, `data/test/fattest directories data` on the
data partition of `Output/test.img`, FAT32 with clusters of 512 bytes):
11 checks, 0 failed: made, empty, again refused, over a file, through a
file, a missing parent and an empty name refused, a file in it, a
directory in a directory, a long name (found in any case), 40 files with
long names in it (120 slots: it grows by several clusters), the parent
listing it. Afterwards `fsck.fat -n` finds the volume consistent (only
the free count set to unknown, as always), and mtools lists `.`, `..`
and every file and reads them. `fattest directories` on the QOS format
(root only: `qosfs` lists the new directories and reads the file in one):
0 failed.

## Long names, executable files, core files

**Long names (written):** `create` and `rename` write a long name (VFAT
parts, the last first, each with the alias's checksum) before an 8.3
alias where a name doesn't fit 8.3 (mixed case, longer, spaces, more
dots): up to 255 characters of printable ASCII, not `" * / : < > ? \ |`,
not ending in a dot or space. The alias is the name's first six usable
characters upper case, `~N` (the first number no entry of the directory
has), and the first three of its extension (`fat::make_alias`,
`fat_entries.cpp`). A name needs as many slots in a row as its parts and
one; a full directory grows by clusters of zeros (not FAT16's root).
Renaming writes the new entry, then deletes the old one with its long
name.

**Executable files: intentionally off-spec.** FAT has no executable flag.
QOS keeps it in the alias: a file is executable when its short name's
extension starts with `QX` (`fat::EXECUTABLE_EXTENSION`); the third
character is the executable's owning clearance (`Docs/FileSys.txt`): an ASCII
digit (`QX2`: clearance 2), anything else the default, 9, as every other file
and directory on FAT (FAT keeps no clearance: `fat::clearance_of`). QOS writes a
space when it marks a file and keeps the character when it marks one
again; `tools/fat_mark_executable.py --group N` sets the digit. The specification has the
alias derived from the long name; QOS chooses its own, which is still a
valid 8.3 name, and the long name's parts carry its checksum, so
`fsck.fat`, `chkdsk`, Windows and Linux accept it and show the long name.
`fs::set_flags` (`Volume::set_flags`) writes the file's entry again
with the name it shows as its long name and a `QX` alias (an 8.3-only
file gets a long name, so its name stays), or with an ordinary alias
again; renaming keeps the mark. A name whose own extension is `qx`
(`notes.qx`) gets `Q_` instead, so it isn't marked by accident. Other
systems make a new alias when they rename or copy a file: the mark goes
then, as `+x` does on FAT under Linux.

**Modules:** the attribute `SYSTEM` is QOS's module flag on FAT
(`fs::MODULE`, as the QOS format's `ATTR_MODULE`): QKernel loads only
files of `mods/` with it. It is FAT's own attribute, so other systems keep
it; `fs::set_flags` sets or clears it in place.

**Test images:** mtools knows nothing of the mark, so `put_system`
(`tools/fat_test_files.sh`) sets `SYSTEM` on the modules (`mattrib +s`)
and marks the programs in `bin` and `test` with
`tools/fat_mark_executable.py` (every regular file of a directory gets
its name as a long name and a `QX` alias; the directory is written again
and grows if it must). `qos_fat16_small.img` is 12MB (2.5MB, then 6MB before): QOS's modules
and programs take over 6MB, and `padding.bin` fills the rest but 100KB.

Checked (QEMU, the data partition, through `probed`): long names
created, read back in another case, listed by mtools with their aliases;
a downloaded program refused until marked, then run, still run after a
rename, refused again after unmarking (`MYECHO~1.QX` on the host);
`notes.qx` not executable (`NOTES~1.Q_`); QOS booted from
`qos_fat32.img` loads its 17 modules by `SYSTEM`, and one without it is
skipped (also on the QOS format, `qosfs chmod -m`); `fsck.fat` finds the volume consistent (only the free count
unknown, as always). `fattest`'s new checks (long names, the mark) are
written but the full run wasn't repeated.

## What a volume remembers (FAT16 and FAT32)

`fat_caches.h`: a file read or written a piece at a time (a program's
stdio buffer, a line it flushes: `pcre2test` flushes after each input
line) cost a walk from the start each time; with 512-byte clusters a
file's write at offset N followed N / 512 FAT entries, so writing a file
that way was quadratic in its size.

- `ChainPositions`: where chains were followed to (first cluster, index in
  the chain, the cluster there; 8, one per file, the latest). `read` and
  `write` go on from the nearest one at or before where they start, and
  remember where they ended. Growing a chain keeps them right; `free_chain`
  (remove, truncate, a file replaced by a rename) forgets them all, since
  the clusters may start another chain later.
- `Lookups`: the last 8 paths `lookup` resolved (up to 128 characters,
  compared exactly), with what they named. `update_entry` (a write's new
  size or first cluster, a truncate) puts the new values in; whatever
  changes a directory (create, make_directory, remove, rename, set_flags,
  truncate) forgets them all once it is done (`ForgetAtEnd`, declared
  after the write lock is taken).
- `ListPositions` and `LookupPlaces`: where a directory's listing got to and
  where the latest lookup in it found its name, so the next goes on from there.
- Readers use them without the write lock: each has a lock of its own and
  a generation that `forget_all` and `update_entry` advance; what a reader
  looked up or walked before a change finished isn't kept after it.

Tested: `fattest` on `qos_fat32.img` and `qos_fat16.img` (103 checks, 0
failed: its check "mixed case: a long name" created `New.txt` next to
`new.txt`, the same name on FAT, and was wrong since long names came; it
now makes `Mixed.txt` and checks that `New.txt` is refused), three
`fattest grow` at once, `fattest fill` on both small images, `fsck.fat`
clean after each.

**Modules on FAT** are with clearance 1 (`fat::CLEARANCE_MODULES`): FAT keeps no
clearance, and a module's ATTR_SYSTEM can only have been set by a program of
clearance 0 or 1 (`Docs/FileSys.txt`). Before, every module on a FAT volume was
clearance 9 and QKernel loaded none (since commit `1bead7e`), so QOS no longer
booted with `FAT=`.

## File times (2026-12-20)

A new entry gets the current time as created, written and accessed; a
write, also one that doesn't grow the file, or a change of size (`update_entry`) sets written and accessed. In
UTC: QOS has no time zone (Linux mounts FAT with `tz=UTC` for the same
reason). `fs::modified(path)` gives the written time as seconds since 1970
(libposix's `st_mtime`, `st_atime` and `st_ctime`); the time comes from
QKernel's `uptime::utc_seconds()`. Not yet: a directory's time when
entries are added or removed (`.` and `..` keep their creation time).
Before, every entry got 1980-01-01 and `stat` gave 1970: Claude Code's
`/resume` and cleanup go by these times.

## Measuring (2026-12-23)

`tools/fatbench.sh [LABEL] [SCALE]` runs `data/test/fatbench`
(`Src/user/fatbench`) in QEMU on a disk of its own (`Output/qos64.img`, then
a fresh data partition of `DATA_MB` megabytes, default 1024, with clusters
of `CLUSTER` sectors, default 8: 4KB, as `mkfs.fat` makes such a
partition; the disk on AHCI, or IDE with `CONTROLLER=ide`), typed into the
shell, and prints its result, kept as
`Output/ports/fatbench/LABEL.txt` to compare with later ones. Its phases are
what unpacking an archive or checking out a repository does, under
`/data/fatbench`: `alike` (25 files with long names that start alike, so
each needs an alias), `tree` (2 directories of 10 files), `large` (256KB
written in pieces of 4KB), `list`, `absent` (5 names looked up in the
`alike` directory that aren't there; before it, since 2026-12-24,
`stream`: 16MB written in pieces of 1MB, as `cp` and `tar` write, read back
and removed outside the phase), `read` (every file read back),
`readlarge`, `rename` (5 files into another directory) and `remove`
(everything, the directories too); `SCALE` multiplies the counts and
sizes. Only the operations are timed; what is checked (contents, that a
renamed file's old name is gone) is checked after each phase. Per phase it prints the time and what `ata`'s sector cache
did meanwhile (`ata::cache_counters`: single-sector reads that hit or missed
it, reads and writes of more sectors straight to the disk, single-sector
writes into it, blocks written back, flushes and how many of those because
the cache was full of dirty blocks). Every file's contents are checked:
`fatbench: N checks, 0 failed`. It must finish within 30 seconds of the
boot (`WAIT`).

First measured on `Output/test64.img` (IDE, a data partition of 68MB:
clusters of 512 bytes, all FAT32 allows there), before any change (the
labels `before`, `before-scale2`), in QEMU with KVM:

| phase | scale 1 | scale 2 |
|---|---|---|
| `alike` | 25 files, 591 ms, 42/s | 50 files, 1441 ms, 34/s |
| `tree` | 20 files, 745 ms, 26/s | 40 files, 1444 ms, 27/s |
| `large` | 256KB, 3744 ms, 68KB/s | 512KB, 7972 ms, 64KB/s |
| `readlarge` | 256KB, 93 ms, 2750KB/s | 512KB, 321 ms, 1592KB/s |

The phases that write repeat within about 5%; those of a few milliseconds
depend on when the background flush runs. File data is written a sector at
a time into the cache (`large`: 2623 single-sector writes, none of more
sectors), which fills with dirty blocks and is flushed (17 of 18 flushes).

Each step since, at scale 1 (label in brackets):

| step | `alike` | `tree` | `large` | `readlarge` |
|---|---|---|---|---|
| before (`before`) | 591 ms | 745 ms | 68KB/s | 2750KB/s |
| `ata` logs no line per sector, only failures and flushes (`nolog`) | 314 ms | 377 ms | 125KB/s | 8504KB/s |
| a long name's alias: one pass over the directory for its 8.3 names, sorted, instead of one per number tried (`alias`) | 308 ms | 377 ms | 125KB/s | 7347KB/s |

On that disk, file data could only go a sector at a time: `fs` writes at
most a cluster per command. With 4KB clusters (`alias-4k`) it goes a
cluster at a time, but on IDE each write command took about 9 ms (the
same with the image in the host's memory: QEMU's IDE with `ata` polling
the status), and `large` stayed at 111KB/s. On AHCI, as on the E-350 and
the installed QEMU, scale 1 is 4 to 40 times faster (`probe-ahci`); from
here on measured there, at scale 10, where what grows with a directory's
size shows:

| step | `alike` (250) | `list` (250) | `read` (450) | `rename` (50) | `remove` (451) | `large` |
|---|---|---|---|---|---|---|
| AHCI, 4KB clusters (`ahci-scale10`) | 7279 ms | 3097 ms | 1770 ms | 1011 ms | 1895 ms | 5659KB/s |
| a listing goes on from where the last `fs::entry` got to (`ListPositions`, `listing-scale10`) | 7155 ms | 29 ms | 1809 ms | 966 ms | 1707 ms | 5535KB/s |
| `place` in one pass over the directory: a name already there, the 8.3 names for the alias, free slots (was three; `create` no longer looks the name up first; `survey-scale10`) | 3974 ms | 28 ms | | 957 ms | 1783 ms | |
| `create` puts the new entry into `Lookups`: the `status` before a write and the write find it without a scan (`made-scale10`, 3 more checks: a name there refused as it is, in another case, as its alias) | 2373 ms | 28 ms | 1712 ms | 970 ms | 1831 ms | 5555KB/s |
| a lookup starts where the latest one in that directory found its name, then goes round to the start (`LookupPlaces`; forgotten for a directory when an entry is written into it or it is removed; `places2-scale10`) | 2429 ms | 25 ms | 228 ms | 971 ms | 272 ms | 5755KB/s |

Until then `rename` also timed `fatbench`'s own checks (reading the moved
file back, that the old name is gone), and `remove` listed each directory
before removing it. Since, only the operations are timed and the checks
come after each phase, with a phase of its own for names that aren't
there (`absent`: 50 lookups in the directory of 250 long names), at
scale 10 (`pure-scale10`): `rename` 171 ms, `remove` 230 ms, `absent`
673 ms (13.5 ms each: a lookup of a name that isn't there reads the whole
directory, 78 sectors, more than `ata`'s cache holds, so a disk command
for each; the pass of `create` is the same).

The FAT16 side of these changes is the same code; `fattest` hasn't been
run on FAT16 since (its boot images would have to be made again for
64-bit).

A directory of 250 long names takes about 40KB, more than `ata`'s cache of
16KB: each scan of it reads it from the disk again.

| step | `alike` | `absent` | `read` | `rename` | `remove` | `tree` | `large` |
|---|---|---|---|---|---|---|---|
| (`pure-scale10`) | 2356 ms | 673 ms | 234 ms | 171 ms | 230 ms | 391 ms | 428 ms |
| lookups compare a long name part by part (`fat::NameMatcher`; no change: the time is disk commands, `matcher-scale10`) | 2325 ms | 673 ms | 234 ms | 194 ms | 238 ms | 378 ms | 443 ms |
| `ata`'s cache 1MB of 4KB blocks, a miss reads the block (`split-a`, `split-b`) | 310-685 ms | 2 ms | 120-178 ms | 3 ms | 4-5 ms | 416-441 ms | 491-535 ms |
| the cache 8MB, growing to 128MB (buckets, the clock, a dirty list; `grow-scale10`; with chunks of 16 blocks, at most 2, the same 1501 checks pass, `tiny-scale10`) | 116 ms | 2 ms | 37 ms | 2 ms | 3 ms | 558 ms | 617 ms |
| the directory cursor hands out its sector's slots in place (`std::start_lifetime_as_array`, a long name's part `std::start_lifetime_as`) instead of copying each (`inplace-scale10`; `absent` 20911 → 44052 names/s) | 96 ms | 1 ms | 34 ms | 1 ms | 3 ms | 584 ms | 625 ms |

Writing a file's new clusters (2026-12-24, scale 1, with the phase
`stream`, 16MB in pieces of 1MB; Node's 35MB `.tar.xz` took about a minute
to unpack on the installed QEMU, `cp` wrote 6MB/s):

| step | `stream` | its commands |
|---|---|---|
| a cluster at a time: found, its data written, linked in the FAT; before each data write the dirty FAT sectors written back a sector a command (`write-before`) | 2376 ms (6.9MB/s) | 4096 data writes, 8275 write-backs, 16399 cached writes, 24592 cached reads |
| a run of free clusters one after another at a time (`find_free_run`): its data in one write, its FAT entries a sector at a time (`link_run`), then the one before points to it (`write-runs`, `write-runs2`; FAT16 the same, `fat16-runs`, `FAT_BITS=16 DATA_MB=200`) | 69-76 ms (220MB/s) | 16 data writes, 111 write-backs, 143 cached writes, 224 cached reads |

The other phases did the same commands as before (one cluster per write);
their times vary with the host. `fsck.fat -n` on the partition after the
run: clean (FAT32's FSInfo free count is "unknown", as `fs` sets it on its
first change). The order is the one before: the data, then the run's chain,
then the link to it, so a cut leaves the file as it was or with the run.

With the directories in the cache, what's left is writing: `tree` and
`large` write back the FAT's and the directory's dirty sectors one at a
time before each direct write of file data (1934 write-backs in `large`),
and `alike`'s small files fill the cache with dirty sectors until it is
flushed. How long those take varies from run to run (`alike` 310 or
685 ms with the same counts): in QEMU a flush is an fsync of the image on
the host.

The alias pass grows with the names that start alike: at scale 2 `alike`
(50 files) took 1177 ms and 18171 sector reads before it (`nolog-scale2`),
763 ms and 4930 after (`alias-scale2`). The same change is in FAT16's
`place`, not run there (`fattest` on FAT16 needs its boot images made
again for 64-bit).

## Not yet

- Serving FAT next to the QOS volume: done for the boot disk's data partition, mounted at `data` (`Docs/PartitionedDisk.md`); the test mode (a FAT disk serving every path instead of the QOS volume) stays for these images. More volumes are mounted by name (`etc/mounts.conf`, `sbin/mount`: `Docs/PartitionedDisk.md`, "More volumes"); a FAT partition of another disk replaces QOS's files only if it holds `mods/`.
- Keeping FSInfo's free count right instead of setting it to unknown (counting the free clusters when opening, and writing FSInfo with every change: one more sector per allocation).
- A directory's time when entries are added or removed (above); the backup boot sector is never written (nothing changes the boot sector).
