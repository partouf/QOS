# FAT16 in the module fs: plan

FAT is the file system every other system can read and write: Linux,
Windows, macOS, cameras, firmware. The goal: FAT16 as an alternative to
the QOS format (QosFs) for QOS's own files, so the disk can be made and
checked with the host's tools. Booting from FAT isn't possible yet (the
boot sector, stage 1 and stage 2 read the QOS format), but everything
after stage 2 reads its files through the module `fs`: with a FAT16 disk
attached, `fs` serves every file from it, so QKernel loads its other
modules and the programs from FAT, and programs read and write there.

Status (2026-12-06): milestones 1-4 done, and of milestone 5 creating and
deleting files (`fs::create`, `fs::remove`: 8.3 names only). The test images
(`tools/make_fat16.sh`, among them `Output/qos_fat16.img` with QOS's own
`mods/`, `bin/` and `etc/`), `FAT=` in `run.sh`, the structures
(`Src/modules/fs/fat16.h`), finding a volume, and every export of `fs`
served from it when there is one: `FAT=Output/qos_fat16.img ./run.sh`
loads `testmod`, `serial`, `channels`, `startup`, `motd`, `ls` and
`typing` from FAT, and `motd` writes its counter into `etc/motd.txt`
there. Decisions:
1 as above (FAT replaces QosFs, not a directory `fat`), 2 done (`mtools`
is installed; without it the script downloads the Ubuntu package and
unpacks it into `Output/mtools`, no root needed), 3 done (long names,
reading, ASCII), 4 done (writing into files that exist; then creating and
deleting files too, which QosFs can do since as well: `Modules.md`). FAT has no "executable": every file is (as Linux shows
FAT files by default).

## Decisions for you

Each comes with a recommendation.

1. **Where does the FAT volume appear in QOS's paths?** Decided: as an
   alternative to QosFs, not beside it: a FAT16 disk attached replaces the
   QosFs for every path (`bin/ls`, `etc/motd.txt`, deeper paths like
   `docs/deeper/note.txt` too). A mount table (both at once) is for later.
2. **Installing `mtools` on the host** (`sudo apt install mtools`): puts
   files into a FAT image without mounting it (`mcopy`, `mdir`, `mtype`,
   no root needed). `mkfs.fat` and `fsck.fat` are already there; without
   `mtools` the test image has no files in it.
   *Recommendation: install it.*
3. **Long names (VFAT) from the start?** Linux and `mcopy` give a file
   called `readme.txt` an 8.3 name `README.TXT` plus a long name, or the
   lowercase flags in the entry. Without long names, QOS shows
   `README.TXT` and names longer than 8.3 as `LONGNA~1.TXT`.
   *Recommendation: milestone 3, right after reading works; reading only,
   ASCII only.*
4. **How far does "minimal" go?** Reading, then writing into files that
   exist (overwrite, grow). Creating and deleting files needs new exports
   in `fs`.
   *Recommendation: reading and writing into files that exist; creating
   and deleting together with QosFs later.*

## Out of scope

FAT12 (floppies) and FAT32 (anything above about 2GB) and exFAT; writing
long names; code pages (names beyond ASCII show as `?`); time stamps
(until modules can read the clock, see `Kernel.md`, Time); the dirty and
error bits in `FAT[1]` (read, never changed); booting from FAT; sector
sizes other than 512 bytes.

## How it fits into the module fs

Today `fs` serves one `QosFs` (`qos/storage/qos_fs.h`, in
`Src/cpp/common/` because stage 2 uses it too) on the first ATA disk, and
calls some of its own functions (`file_entry`, `vdir_entry`,
`is_directory`) besides the `FileSystem` interface.

- **The FAT code lives in the module only**: `Src/modules/fs/fat16.h`,
  `fat16.cpp` (namespace `fs::fat16`: its boot sector, layout, 16-bit FAT,
  the fixed root), next to FAT32's `fat32.h`, `fat32.cpp`
  (`Docs/Fat32.md`); what both share, the directory entries, long and 8.3
  names and how a directory's slots become entries, is in `fat_entries.h`,
  `fat_entries.cpp` (namespace `fs::fat`), and `fs` uses either through
  `fat::Volume` (`fat_volume.h`). Stage 2 never reads FAT, so it doesn't
  belong in `Src/cpp/common/`, and a change to it is `./build.sh fs` only.
- **Finding the volume** (`init`, `find_fat_volume`): for every other disk
  than the boot disk (IDE or AHCI), what the module `ata` found on it
  (`ata::table`, `ata::partition`; `Docs/Partitions.md`): a disk without a
  partition table as a whole (what `mkfs.fat` on a file makes), else each
  partition, MBR or GPT, in order; at each, `fat16::Volume::open(device,
  first sector, sectors)` checks the boot sector, then FAT32's. The first
  volume found: one line, `fs: files from FAT16 on disk 1, label
  QOSSYSTEM, 8167 clusters of 2048 bytes` (`, partition at sector 2048` in
  a partition); anything else stays silent.
- **Serving from it**: with a FAT volume found, `fs::status`, `size`,
  `read`, `entry` and `write` serve every path from it instead of the
  `QosFs` (`fat_volume` in `disk.cpp`, FAT16 or FAT32). `bin/ls`,
  `bin/cat` and `std::filesystem` in programs work unchanged. QKernel's
  `install_modules` lists `mods` through `fs` and skips `pci`, `ata` and
  `fs`, which stage 2 already loaded from the QosFs.
- **The exports stay as they are** (`qos/modules/fs.h`): stateless, every
  call finds the file by its path.
- **Several processors**, as in `QosFs`: every operation works in sector
  buffers on its own stack, so reads need no lock; writes take one
  `write_lock_` (cluster allocation, FAT and directory updates). A read
  during a write sees the old size or the new one (data first, then the
  FAT, the size last).

## The format, as far as the plan needs it

From the references below; sector numbers are relative to the volume's
first sector (the partition's, or 0 without partitions).

**Boot sector, BIOS Parameter Block (BPB)** (offset, size):

| Field | Offset | Size | Check |
|---|---|---|---|
| `BS_jmpBoot` | 0 | 3 | `EB xx 90` or `E9 xx xx` |
| `BPB_BytsPerSec` | 11 | 2 | 512 (the only size QOS takes) |
| `BPB_SecPerClus` | 13 | 1 | a power of 2, 1-128; at most 32KB per cluster |
| `BPB_RsvdSecCnt` | 14 | 2 | not 0 (1 on FAT16) |
| `BPB_NumFATs` | 16 | 1 | at least 1 (normally 2) |
| `BPB_RootEntCnt` | 17 | 2 | not 0; 512 is usual |
| `BPB_TotSec16` | 19 | 2 | 0: use `BPB_TotSec32` |
| `BPB_Media` | 21 | 1 | `0xF0`, `0xF8`-`0xFF` |
| `BPB_FATSz16` | 22 | 2 | not 0 (0 means FAT32) |
| `BPB_HiddSec` | 28 | 4 | sectors before the partition (not needed: QOS knows where it is) |
| `BPB_TotSec32` | 32 | 4 | |
| `BS_BootSig` | 38 | 1 | `0x29`: the next three are there |
| `BS_VolID` | 39 | 4 | |
| `BS_VolLab` | 43 | 11 | `NO NAME    ` without a label |
| `BS_FilSysType` | 54 | 8 | `FAT16   `: informational only, never used to decide the type |
| signature | 510 | 2 | `0x55 0xAA` |

**Layout and the type**, as the Microsoft specification gives them:

```
RootDirSectors   = (BPB_RootEntCnt * 32 + 511) / 512
FirstFATSector   = BPB_RsvdSecCnt                       (copy k: + k * BPB_FATSz16)
FirstRootSector  = BPB_RsvdSecCnt + BPB_NumFATs * BPB_FATSz16
FirstDataSector  = FirstRootSector + RootDirSectors
TotSec           = BPB_TotSec16 != 0 ? BPB_TotSec16 : BPB_TotSec32
DataSec          = TotSec - FirstDataSector
CountofClusters  = DataSec / BPB_SecPerClus             (rounded down)
FirstSectorofCluster(N) = (N - 2) * BPB_SecPerClus + FirstDataSector
```

The type depends on the cluster count and nothing else: fewer than 4085
is FAT12, fewer than 65525 FAT16, else FAT32 (the `<` are deliberate).
QOS takes 4085 to 65524 clusters. Clusters are numbered from 2; the
highest is `CountofClusters + 1`. The volume must fit the disk (or the
partition).

**The FAT** (16-bit entries; entry N at byte `2 * N` of the FAT, never
across a sector boundary):

| Value | Meaning |
|---|---|
| `0x0000` | free |
| `0x0002`-`0xFFF6` | the next cluster of the chain |
| `0xFFF7` | bad cluster |
| `0xFFF8`-`0xFFFF` | end of chain (written as `0xFFFF`) |

`FAT[0]` is `BPB_Media` with all other bits 1 (`0xFFF8`); `FAT[1]` is an
end of chain whose top bits are flags: `0x8000` clean shutdown, `0x4000`
no disk errors (1 = fine). Writes go to every copy of the FAT.

**The root directory** of FAT16 is fixed: `BPB_RootEntCnt` entries in the
`RootDirSectors` sectors from `FirstRootSector`, not in clusters. Other
directories are files with the `DIRECTORY` attribute and a cluster chain,
starting with `.` (own cluster) and `..` (the parent's, 0 for the root).

**A directory entry** (32 bytes):

| Field | Offset | Size | |
|---|---|---|---|
| `DIR_Name` | 0 | 11 | 8 + 3 characters, upper case, padded with spaces |
| `DIR_Attr` | 11 | 1 | `0x01` read-only, `0x02` hidden, `0x04` system, `0x08` volume label, `0x10` directory, `0x20` archive; `0x0F` = a long name entry |
| `DIR_NTRes` | 12 | 1 | `0x08`: name in lower case, `0x10`: extension in lower case (Windows NT, Linux) |
| `DIR_CrtTimeTenth`, `DIR_CrtTime`, `DIR_CrtDate`, `DIR_LstAccDate` | 13-19 | | ignored |
| `DIR_FstClusHI` | 20 | 2 | 0 on FAT16 |
| `DIR_WrtTime` | 22 | 2 | hours (15-11), minutes (10-5), seconds / 2 (4-0) |
| `DIR_WrtDate` | 24 | 2 | year - 1980 (15-9), month (8-5), day (4-0) |
| `DIR_FstClusLO` | 26 | 2 | first cluster; 0 for an empty file |
| `DIR_FileSize` | 28 | 4 | bytes; 0 for a directory |

`DIR_Name[0]`: `0x00` free and nothing after it (stop), `0xE5` free
(deleted), `0x05` stands for a first character `0xE5`, `0x2E` the `.` and
`..` entries. Entries with the volume label bit (and not `0x0F`) are
skipped. Names are compared without regard to case (ASCII).

**A long name** (VFAT) is a run of entries with `DIR_Attr = 0x0F` just
before the 8.3 entry it belongs to, the last part first:

| Field | Offset | Size | |
|---|---|---|---|
| `LDIR_Ord` | 0 | 1 | part number 1-20 (bits 0-4); `0x40` marks the last part (the first on disk) |
| `LDIR_Name1` | 1 | 10 | characters 1-5 (UCS-2) |
| `LDIR_Attr` | 11 | 1 | `0x0F` |
| `LDIR_Type` | 12 | 1 | 0 |
| `LDIR_Chksum` | 13 | 1 | checksum of the 8.3 name |
| `LDIR_Name2` | 14 | 12 | characters 6-11 |
| `LDIR_FstClusLO` | 26 | 2 | 0 |
| `LDIR_Name3` | 28 | 4 | characters 12-13 |

13 characters per entry, at most 255; after the last one `0x0000`, then
`0xFFFF` up to the end of the entry. The run belongs to the 8.3 entry
only if every part's checksum matches:

```
sum = 0
for i in 0..10: sum = ((sum & 1) << 7) + (sum >> 1) + name[i]   (8-bit)
```

A run that doesn't match (an older system renamed or deleted the 8.3
entry) is ignored: the 8.3 name counts.

## Milestones

Each one is small, ends in something visible, and leaves the system
working if we stop there.

1. **A test image and finding it**
    - `tools/make_fat16.sh`: `mkfs.fat -F 16 -n QOSTEST` on a 16MB file
      `Output/fat16.img` (no partitions), then `mcopy` a few files and a
      directory into it: a short text, a file of several clusters with a
      known pattern, `docs/readme.txt`, an empty file.
    - `run.sh`: `FAT=Output/fat16.img` attaches it as IDE disk 1 (like
      `--scratch`).
    - `fs` finds it: the line `fs: FAT16 on disk 1, ...`; checks the BPB
      as in the table; a disk without FAT16 stays silent.
    - Also tested with an MBR: the same image behind a partition table
      (`sfdisk`, type `0x06`).
    - Done: both images and one QEMU made of a directory (`qemu-img
      convert -f vvfat fat:16:DIR`: 504MB, partition at sector 63, 8KB
      clusters) are found with the cluster counts `fsck.fat` gives; a
      temporary listing of the root directory with each chain matched
      `mdir`; FAT12, an empty disk and no second disk: no line.
2. **Reading, 8.3 names**
    - Directories: the fixed root, subdirectories through their chain;
      `.`/`..`, deleted entries, the volume label and long name entries
      skipped; `0x00` ends the list.
    - Names: the 8.3 name as `name.ext` (no dot without an extension), in
      lower case where `DIR_NTRes` says so; paths compared without regard
      to case.
    - Files: follow the chain to the cluster of `offset`, read whole
      sectors straight into the caller's buffer, partial ones through a
      sector on the stack (as `QosFs::read` does).
    - Checks: a chain that ends early, points outside the volume
      (`< 2` or `> CountofClusters + 1`), hits a free or bad cluster: the
      call fails, nothing is read past the size. (A chain longer than the
      size needs isn't checked: only what the size covers is read.) A
      directory chain is walked at most `CountofClusters` clusters, so a
      loop ends.
    - `fs::status`, `size`, `read`, `entry` for every path.
    - Done (`fat16::Volume::entry`, `lookup`, `read`;
      `detail::DirectoryCursor` walks a directory's slots, reading each
      sector once). Tested with `data/test/fattest` (below).
3. **Long names, reading**
    - Collect the run of `0x0F` entries before an 8.3 entry, check order
      and checksum, put the name together (ASCII; anything else `?`).
    - `fs::entry` returns the long name (`Entry::name` holds 48
      characters, `name_length` the whole length); a path matches either
      the long or the 8.3 name.
    - Done (`detail::LongName`: parts in order from the one with `0x40`,
      the same checksum in every part and matching the 8.3 entry, else the
      8.3 name counts; a deleted entry or the volume label drops a name
      being collected). Not tested yet: a long name with a wrong checksum.
4. **Writing into files that exist**
    - Within the size: like reading, sector by sector (read, change,
      write for partial sectors).
    - Past the size: the rest of the last cluster first, then free
      clusters from the FAT (searching from the last one taken), written
      in this order: data, the FAT entries (every copy), then the
      directory entry's size (and the first cluster, for an empty file).
      Interrupted, at most clusters stay taken beyond the size or without
      a file, never a size beyond the data. (A run cut off by stopping QEMU
      while filling: `fsck.fat` found a chain longer than the file's size,
      which it trims, and the second FAT copy behind the first; the data
      within the size was right.)
    - A full volume: write what fits, `done` says how much.
    - Checked on the host: `fsck.fat -n Output/fat16.img` finds nothing,
      `mtype` shows what QOS wrote.
    - Done (`fat16::Volume::write`, under `write_lock_`, held while the
      device writes; `find_free_cluster` searches the first FAT from
      `free_hint_` on and around; `set_cluster` writes every copy;
      `update_entry` changes the size and first cluster in place, through
      `Found::entry_sector`/`entry_offset`). A new cluster: its data, then
      it ends the chain, then the cluster before it points to it (or the
      directory entry, for an empty file); the size last, also after a
      failure for what was written and linked. Time stamps aren't changed.
      A full volume: tested (below).
    - Slow: about 11KB/s under KVM, because the `BlockDevice` adapter
      flushes the disk's cache after every write (its contract: on the
      medium when it returns), and a cluster costs about five writes (its
      data, its FAT entry and the one before it, in both FAT copies).
      Better: flush once at each step of the order (after the data, after
      the FAT, after the size) instead of after every sector; and write a
      FAT sector once for neighbouring entries.
5. **Creating and deleting files**, then later directories, time stamps
   (once modules can read the clock), FAT12 for floppy images, FAT32.
    - Done: `fs::create(path)` (new exports in `qos/modules/fs.h`; false on
      the QOS format, which can't yet) makes an empty file: 8.3 names only,
      each part in one case (`new.txt`, `NEW.TXT`, `new.TXT`; `New.txt`
      needs a long name, which isn't written), the characters FAT allows;
      in a deleted slot or from the end mark on; a full subdirectory grows
      by a zeroed cluster (the root has a fixed size: full is full); dates
      1980-01-01 (no clock for modules yet), attribute `ARCHIVE`.
      `fs::remove(path)` deletes a file (not a directory): the entry and
      its long name's parts marked `0xE5` first, then its chain freed.

## Testing

| Milestone | How |
|---|---|
| 1 | the line with label and cluster count, without partitions and with an MBR; a disk with something else on it (`--scratch`): no line, boot goes on |
| 2 | `data/test/fattest` (49 checks, run from `mods/startup` with `FAT=Output/qos_fat16.img`): `pattern.bin` whole and in pieces of 1, 7, 511, 512, 513, 2047, 2048, 2049, 4096 and 6000 bytes, the end, past the end, across a cluster; 8.3 names in any case; `docs/deeper/note.txt`; directories, their entries (no `.`/`..`); names that don't exist, paths through a file, leading, trailing and double slashes; writing refused. Results: 0 failed (also three at once on CPUs 1-3, twice); without a FAT disk 37 failed; with `pattern.bin`'s chain cut after 5 clusters (a free entry in both FATs) the 12 reads past the cut failed, no exception. `bin/ls` lists the FAT tree as `mdir` does. |
| 3 | names as `mdir` shows them (`fattest`: the long name, its 8.3 name, `status` giving the long name, the root listing it; `data/test/hello` in `qos_fat16.img` has one too); still to do: a long name whose checksum is wrong shows the 8.3 name |
| 4 | `data/test/fattest` on a fresh image (61 checks, 12 of them writing): overwriting, growing inside a cluster, across clusters, from a cluster's end, at a cluster boundary, an empty file growing, 100000 bytes in pieces of 4000, the long name's file; refused: a gap past the size, a directory, a missing file. Results: 0 failed; on the host `fsck.fat -n` clean (both FATs the same, no lost clusters) and every file copied out with `mcopy` equal to what was written; `motd` writes its counter on FAT. `fattest grow parN.bin N` three at once on CPUs 1-3 (60000 bytes each in pieces of 1500): 0 failed, files right, `fsck.fat` clean, twice; without the write lock 3 of 6 checks failed and `fsck.fat` found the FATs different and a chain longer than its file (two writers took the same free cluster). A full volume: see 5. |
| 5 | `data/test/fattest` (93 checks now, 21 of them creating and removing, 11 renaming and moving: in the root, another case, into `docs`, over a file, refused for long names, directories and what's missing): `new.txt` made, written, read; made again (also as `NEW.TXT`, and as a long name's 8.3 name): refused; mixed case, too long, two dots, bad characters, an empty extension, a missing directory: refused; `docs/new2.TXT` keeps its cases; 70 files in `docs/deeper` (it grows past the 64 slots of its cluster), then removed again; removing `UPPER.TXT`, a long name (gone under both names), a directory (refused), a missing file (refused); a new file in a deleted slot. 0 failed; `fsck.fat` clean (no orphaned long name parts), `mdir`/`mtype` show the files. `fattest fill fill.bin` on `qos_fat16_small.img` (about 100KB free): writes until full (102400 bytes, every free cluster), a further write writes 0, reads back right, removes it and fills again to the same size: 8 checks, 0 failed; `fsck.fat` clean with 5047/5047 clusters taken, `fill.bin` as written. |

## Risks and open questions

- **The directory and long name layouts** came from Wikipedia and a
  summary of Microsoft's document (the research couldn't read that part
  verbatim). Checked against the images of `tools/make_fat16.sh` and one
  of QEMU's: offsets, the long name parts last first (`0x42`, then
  `0x01`), the checksum (`0x02` for `ALONGF~1TXT`, also a `static_assert`),
  the date `0x5D86` = 2026-12-06, `FAT[0] = 0xFFF8`. mtools gives a lower
  case 8.3 name (`hello.txt`) no long name but the case flags
  (`DIR_NTRes = 0x18`); QEMU's `vvfat` gives it a long name instead: both
  need handling in milestone 2.
- **Speed**: the exports are stateless, so every call walks the chain
  from the first cluster to `offset`. The FAT's sectors come from the
  `ata` module's cache, so that is reading memory, not the disk; a big
  file read in small pieces still costs O(n^2) in chain steps. A small
  cache (last path, cluster at last offset) is the fix when it matters.
- **Module size**: `fs` grows; every file is at most 65535 bytes.
- **QEMU's `vvfat`** (`-drive file=fat:16:dir`) shows a host directory as
  a FAT16 disk, without making an image. Its maintainers call it
  unmaintained and not for real use: fine for a quick look, not for the
  tests.
- **mkfs.fat on small images**: below about 2MB it can't make FAT16 (too
  few clusters) and refuses; 16MB gives clusters of 2KB.

## References

- Microsoft, *FAT: General Overview of On-Disk Format* (the "FAT
  specification", fatgen, v1.02/1.03), a copy:
  <https://www.pjrc.com/docs/specs/disk/fat_spec.html>; v1.03 as PDF:
  [Microsoft Extensible Firmware Initiative FAT32 File System
  Specification](https://cscie92.dce.harvard.edu/spring2024/Microsoft%20Extensible%20Firmware%20Initiative%20FAT32%20File%20System%20Specification,%20Version%201.03,%2020001206.pdf).
  The BPB, the formulas, the cluster count rule, FAT entry values.
- Wikipedia, [Design of the FAT file
  system](https://en.wikipedia.org/wiki/Design_of_the_FAT_file_system): every
  field, the long name entries, partition types (`0x04`, `0x06`, `0x0E`),
  the history of the limits.
- OSDev wiki, [FAT](https://wiki.osdev.org/FAT): an implementer's view.
- Linux, [vfat.txt](https://googlers.googlesource.com/maze/linux/+/v2.6.15/Documentation/filesystems/vfat.txt):
  how Linux reads and writes long names.
- Microsoft Learn, [FAT16 and FAT12 file
  systems](https://learn.microsoft.com/en-us/previous-versions/aa364045(v=vs.85))
  and [The FAT file
  system](https://learn.microsoft.com/en-us/archive/technet-wiki/6771.the-fat-file-system).
- Andries Brouwer, [FAT notes](https://www.win.tue.nl/~aeb/linux/fs/fat/fat-1.html):
  the format as found in practice.
- mtools, [FAT size calculation](https://www.gnu.org/software/mtools/manual/fat_size_calculation.pdf):
  why fatgen's FAT size formula can be wrong (only matters for formatting).
- QEMU's [vvfat.c](https://qemu.googlesource.com/qemu/+/refs/heads/master/block/vvfat.c)
  and the [maintainer's
  warning](https://lore.kernel.org/qemu-devel/161287985051.32649.84804766016914672.malone@gac.canonical.com/).
