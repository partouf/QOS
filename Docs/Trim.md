# TRIM

The goal: QOS tells an SSD which sectors hold nothing any more, so the drive needn't keep copying them around
(less wear, steadier writes; an image file on a virtual machine's host gets smaller). A sector in use must
never be told so, whatever goes wrong: a wrong one is lost data.

**A plan (2026-12-31), nothing built.** What is the user's to choose is under "Open choices"; the steps before it
are the same whichever way those go.

## What we know

**From two real drives** of this build machine, read out through Linux (nothing sent to them), and from Linux 7.4's
source:

| Question | Samsung 870 (SATA) | Samsung 960 EVO (NVMe) |
|---|---|---|
| Does it take TRIM? | yes | yes |
| Smallest unit Linux uses | 512 bytes | 512 bytes |
| Largest request Linux sends | 2GB less 32KB: one 512-byte page of 64 ranges, 65535 sectors each | 2TB |
| Ranges in one Linux request | 1 (made into up to 64 entries) | 256 |
| Faults with TRIM in Linux's lists | only when it is *queued* | none |

This machine's three hard disks don't take it.

**The commands:**

| | SATA | NVMe |
|---|---|---|
| Command | DATA SET MANAGEMENT (`0x06`), feature bit 0 | Dataset Management (`0x09`), attribute bit 2 (deallocate) |
| Whether it is there | IDENTIFY word 169 bit 0 | `ONCS` bit 2 |
| Data | 8 bytes a range: 48 bits sector, 16 bits count; 64 in 512 bytes | 16 bytes a range: attributes, 32 bits count, 64 bits first block; at most 256 |
| Largest | word 105: 512-byte pages per command; 0 = not said, then 1 | `DMRL`, `DMRSL` (0 = no limit of its own) |
| Unit | none in the standard: 1 sector | `NPDG`, `NPDA` (`NPDGL`, `NPDAL`), if `NSFEAT` says they count |
| What a trimmed sector reads as | word 69: bit 14 always the same, bit 5 zeros | `DLFEAT` |

Checked in Linux's and QEMU's source, not in the ATA and NVMe standards themselves.

**Three facts that decide the design:**

- TRIM is advice: a drive may ignore all or part of it and still say "done" (the reason Linux trusts the
  "reads as zeros" bits only for drives on a list). So QOS **never relies on what a trimmed sector reads as**.
- The faults drives are known for are nearly all in *queued* TRIM. QOS sends one command at a time, unqueued.
- Linux: SanDisk SD7, SD8 and SD9 "lock up hard on large trims", so it sends them at most 128MB at a time.

## The design

A file system says which sectors are free, `ata` checks and sends, the driver makes the command:

| Layer | What is added |
|---|---|
| `Drive` (`Src/modules/ata/drive.h`) | `trim_limits()`: unit and alignment in sectors, ranges per command, sectors per command; a unit of 0: doesn't take it (the default). `trim(ranges)`: one command |
| `AddedDisk` (`qos/modules/ata.h`) | the same limits and a `trim` function, `nullptr` if there is none: how `nvme` reports it |
| `BlockCache` | `trim(drive, ranges)`: under the drive's command lock, dirty sectors written first (as before a long write), the command, then the cached copies of those sectors dropped, also after a failure |
| `ata` | `trim_limits(disk)` for everyone; `trim(disk, ranges)`, modules only, for `fs`; `trim_volume(disk, number, first, count)` beside `write_volume`, clearance 0 to 3, for `mkfs` |
| `ext4::Device`, the FAT volumes' device | `trim` with the partition's first sector added and its end checked |
| `OpenedVolume` | `trim(from, least)`: one part of the volume |
| `fs` | `trim(path, from, least, result)`, clearance 0 to 3: one part of the volume `path` is on; says how much was trimmed and where to go on |
| A command, `FITRIM` in `bin/linux` | the loop over the parts |

**The checks in `ata::trim`,** for every caller:

- through `writable_drive()`, as every write: a QOS that runs from memory trims none of the machine's disks until
  `allow_writes`, and a read-only drive none at all
- never sector 0; never past the disk's end
- each range rounded **inwards** to the drive's unit, counted from the disk's sector 0 (a partition needn't start on
  one); what is left empty is dropped. With 4096-byte sectors the same rule keeps to whole blocks
- cut to the drive's limits, and to 128MB a command for every drive: that covers the SanDisks without a list

`trim_volume` checks as `write_volume` does: the partition's bounds, and nobody has claimed (mounted) it.

**A failure harms nothing.** The command reports it and stops; no file operation ever fails because of TRIM. A drive
that doesn't take it answers "not supported" before anything is read.

## Never a sector in use

**ext4.** One part is one block group (128MB with 4KB blocks), with the volume's change lock held:

1. `Volume::commit()`. After it, the bitmaps on the disk are the committed ones, everything is flushed and the
   journal is empty. So nothing on the disk refers to a block that is free in them, and a replay after a power cut
   can't bring back an older use.
2. The group's bitmap, through `load_block_bitmap`: its checksum and its number of free blocks must be right. A
   group whose bitmap was never written (`NO_BLOCK_BITMAP`) gets the one QOS calculates.
3. A second opinion: superblock and descriptor copies, every group's bitmaps and inode tables (with `flex_bg` they lie
   in other groups) and the journal, calculated from the descriptors. If a free run touches one, the volume is
   damaged: nothing is trimmed, and the command says so.
4. The free runs of at least the wanted length go to `ata::trim`, as many in a command as fit.
5. The lock is let go. Only now can a change take these blocks, so its writes always come after the TRIM.

File contents go to new blocks before the commit that makes them the file's; the lock and step 1 cover that:
there are no half-done changes then. Reading goes on meanwhile. Not trimmed at all: a volume that is
read-only for any reason (errors noted, orphans, unknown features) or that failed.

**FAT16 and FAT32.** There is no journal, so the order is made with a flush. One part is the clusters of
up to 128MB, with the volume's write lock held:

1. `ata::flush`: the deleted entries and freed clusters are on the medium. Without it, a power cut could leave a
   file whose clusters are already trimmed.
2. That piece of the FAT is read. A cluster counts as free only if every copy in use says so (with mirroring off,
   the active one).
3. The free runs are trimmed, the lock let go.

Clusters that a cut left without an owner stay taken, so they aren't trimmed until something repairs the volume.

A FAT reader holds no lock: one still reading a file that is deleted meanwhile can get other bytes, as it can today
when the clusters are used again.

**QOS's own volume** (at most 32MB): `QosFs` finds free sectors by walking its tables (`find_overlap`). The same
order as FAT: its write lock, flush, walk, trim. Only up to `last_sector()`: what is behind it isn't the volume's.

**What a trimmed sector reads as** matters nowhere: ext4 writes new blocks whole, FAT doesn't read past a file's
size, and `mkfs` goes on writing its zeros. The tests fill trimmed sectors with rubbish to prove it.

## Each driver

| Driver | What is done |
|---|---|
| AHCI | `AhciPort::run` can send it as it is: command `0x06`, feature 1, the ranges in its 64KB buffer, count = 512-byte pages. `identify()` keeps words 69, 105, 106 and 169 as well |
| NVMe | after its writing (`Docs/Nvme.md`, step 3). The list goes into a whole zeroed 4096-byte page, also for one range: some drives read all 256 (Linux does the same) |
| IDE | QOS drives it without DMA, and this command only exists with DMA. Solution: bus-master DMA in `AtaDisk`, which makes reading and writing faster too; a step of its own. Until then the disk reports a unit of 0; the same SSD on AHCI works |
| USB disks | read only today, and not through `ata`. With writing comes SCSI's UNMAP (`0x42`), its limits from the pages `B0h` and `B2h`; many adapters don't pass it on, and then say so there |

**Drives that do it wrong.** Linux's list, checked against what QOS does:

| Linux's entry | For QOS |
|---|---|
| No queued TRIM (Samsung 840 to 870, Crucial and Micron M500 to MX100, ...) | never queued: nothing to do |
| At most 128MB (SanDisk SD7, SD8, SD9) | the limit for everyone |
| No TRIM at all (`SuperSSpeed S238*`, `M88V29*`) | those two names in the AHCI driver: unit 0 |
| Reads as zeros after TRIM (a list of good ones) | never relied on |
| NVMe: `DEALLOCATE_ZEROES` (some Intel) | the same; no NVMe drive has a "no TRIM" entry |

## Who does the work

An export of `fs` runs on its caller's core, so the program's processor does it, not the boot processor. What others
notice: a write to that volume waits for the part being done, and any use of that disk (a program being
started by the boot processor too) for the one command being carried out. Therefore:

- one call does one part, and holds no lock when it returns
- the program rests between parts (`uptime::nap`), which also lets others on a shared core run
- `ata`'s and `ext4`'s late flush and commit only try their locks, and come back at the next tick: that works
  already

How long a drive takes for one command isn't known. It is measured in step 2, and the 128MB made smaller if
others notice it. The driver's time limit is 10 seconds.

## Open choices

**1. When is it sent?** These can be combined; the first is needed for any of them.

| | Gives | Costs |
|---|---|---|
| a. A command, when asked | everything free, in one go; fits "time is set when asked, no daemon" | somebody has to run it. (Ubuntu does this weekly with a timer) |
| b. `mkfs` trims its partition first (as `mke2fs` does) | a new volume starts clean | a few commands per GB; whatever was on it is gone for good, also for recovery tools |
| c. After deleting, right after the commit (Linux's mount option `discard`) | never needs the command | TRIMs in the middle of other work, partly on the boot processor, which does the late commit; ext4 only at first (`freed_` has exactly those blocks), FAT would need a flush for each |
| d. The installer trims the whole disk after "erase" | the parts without a volume too | what b does already for the volumes; a new raw export beside `raw_write` |

**2. What is the command called?**

| | Gives | Costs |
|---|---|---|
| `sbin/fstrim` | the name and options (`-v`, `-m`, `-a`) people know | a promise to behave like Linux's |
| `sbin/trim`, our own | free to show what we like (parts, time per command) | one more name to know |

With `FITRIM` in `bin/linux`, Linux's own `fstrim` works either way (with `sudo`: like Linux, it needs the
privilege).

**3. QOS's own volume too?**

| | Gives | Costs |
|---|---|---|
| Yes | all of the disk's volumes treated the same | a third file system's code and tests, for at most 32MB, on the volume the machine starts from |
| No, or later | less that can go wrong there | those free sectors stay "in use" for the drive |

**4. Remember what was trimmed?** Linux keeps a mark per block group in memory, so a second run skips what
nothing was freed in.

| | Gives | Costs |
|---|---|---|
| Yes | a second run is short | a bit per group, cleared by every free; forgotten at a restart |
| No | nothing to get wrong | every run sends everything again |

## Steps

Each is useful by itself, and tested before the next.

1. **`ata` and AHCI.** `trim_limits` and `trim` in `Drive`, `AddedDisk`, `BlockCache` and `ata`; the AHCI command; the
   disk's sector size checked in `identify()` (below). `smartctl` shows the limits.
   Files: `Src/modules/ata/` (`drive.h`, `added_drive.*`, `block_cache.*`, `disks.*`, `ahci_port.*`,
   `ahci_registers.h`, `ata_module.cpp`, and a new pure `trim_ranges.*`: rounding, cutting, the entries' bytes),
   `qos/modules/ata.h`.
2. **ext4 and the command.** `ext4/ext4_trim.*` (the runs of a group, the second opinion), `ext4_device.h`,
   `layers/ext4_layer.*`, `opened_volumes.*`, `volume_mounts.*`, `fs_module.cpp`, `qos/modules/fs.h`; the program in
   `Src/user/`. The time per command measured.
3. **FAT16 and FAT32.** `fat/fat16.cpp`, `fat/fat32.cpp`, `fat_volume.h`, sharing the search for runs.
4. **`mkfs`** (choice 1b): `ata::trim_volume` in `table_changes.*`, one call in `Src/user/mkfs/mkfs.cpp`.
5. **Linux programs:** `FITRIM` (`0xC0185879`: start, length, least; the length comes back as bytes trimmed) in
   `Src/user/linux/files.cpp`, on a directory's descriptor, `EPERM` above clearance 3, `EOPNOTSUPP` if the disk
   doesn't take it.
6. **NVMe,** after its writing: `Src/modules/nvme/` (`identify`, `transfer`, `controller`, `disks`).
7. **What was chosen above:** after deleting, the installer, QOS's volume, the marks.
8. **IDE with DMA; USB** when its disks can be written.
9. **A real drive** that may be erased: the files' hashes before and after, the time per command.

## Tests

**On the host** (`tools/tests/run.sh`, `ext4_changes.sh`):

- `trim_ranges`: rounding inwards at every offset, units of 1, 8 and 3 sectors, 65535 and 65536 sectors, 64 and 65
  runs, a disk of more than 2TB, the last sector
- `BlockCache::trim`: a dirty sector inside and just outside the range, a failed command, a read afterwards
- ext4: the test device fills trimmed blocks with rubbish. `ext4_changes_tool` gets "trim" among its random
  operations; after it `e2fsck -fn` finds nothing and `debugfs` reads every file as it should be. Its power cuts too:
  a cut before, during and after a TRIM (any part of the ranges done), replayed by QOS and by `e2fsck`
- FAT likewise, with `fsck.fat` and the files compared
- damaged volumes: a used block marked free with the checksum put right, a wrong count, FAT copies that differ:
  nothing trimmed

**No block in use, checked by something else than our code:** the test device notes every trimmed range and copies
the image at that moment. `dumpe2fs` lists the free blocks of the copy, a small Python script the free
clusters of a FAT; every range has to lie within them.

**In QEMU** (`-drive ...,discard=unmap`, the disk on AHCI, later NVMe with 512 and 4096-byte blocks):

- files written, half of them deleted, the command run: `qemu-img map` shows holes where the free blocks are, the
  image takes less room, the files' SHA-256 are the same, `e2fsck -fn` and `fsck.fat -n` find nothing
- every write, flush and TRIM recorded with QEMU's `blklogwrites`, and the disk rebuilt up to each flush: each of
  those has to pass the same checks
- QEMU killed while it trims and another program writes; started again, the same checks
- a write and a program start from the same disk during a run, with the time they waited
- a drive without TRIM (`discard_granularity=0`), a read-only mount, a QOS run from memory: refused with
  the reason, no command sent

## In the code already there

- SATA disks with 4096-byte sectors were taken for ones of 512: fixed, `AhciPort::identify()` reads words 106,
  117 and 118 (`logical_sectors.h`). TRIM ranges count in those sectors too.
- `smartctl` shows word 169's bit already.
- `ata::history` keeps a command's sector and count, which for TRIM are in its data: step 1 records the first range.

## Not verified

- the ATA and NVMe standards' own text (above: Linux and QEMU)
- how long real drives take for a TRIM, and how much it gains on any of them
- whether the `blklogwrites` of this machine's QEMU (8.2.2) records TRIM as the current source does
