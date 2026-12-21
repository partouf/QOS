# QOS on a partitioned disk

Draft. **Built so far: the data partition without booting from a
partition** (below, "Step 1"). The goal: a disk with an MBR partition table, a
small QOS install in the first partition, and the rest of the disk one
FAT32 partition that QOS mounts by itself at boot, for data. Updating QOS
rewrites only the first partition; the data stays.

## The layout

| Sectors | What |
|---|---|
| 0 | The MBR: boot code, the partition table (4 entries), `0xAA55` |
| 1 – 2047 | Empty (the usual 1MB alignment) |
| 2048 – | Partition 1, active: the QOS file system as `Output/qos.img` has it now (its own boot sector first, then VDIR, root table, QCore, QCore2, QKernel, the files); at most 65,535 sectors (32MB), the format's limit; today's image is about 11MB |
| after it – end | Partition 2, type `0x0C` (FAT32, LBA): the data |

The QOS file system needs no change for this: its tables count sectors
from its own first sector, so it works anywhere once every reader adds
the partition's start.

## The boot chain

| Step | Now | On a partition |
|---|---|---|
| BIOS | loads sector 0 (QOS's boot sector) | loads sector 0 (the MBR) |
| MBR | none | finds the active partition, loads its first sector to `0x7C00`, jumps there with `DL` = the drive and `DS:SI` = its partition entry (the usual convention) |
| Boot sector (`boot.asm`) | reads the root table and QCore from absolute sectors, by CHS | takes the partition's first sector from the entry at `DS:SI` (or from a field written when installed, as FAT's "hidden sectors"), keeps it for stage 1, reads by LBA (`INT 13h AH=42h`) from there |
| Stage 1 (`corefile.asm`, `LOAD_FILE`) | CHS reads, QCore2 within the first track | LBA reads from the partition's start (the first-track limit goes away) |
| Stage 2 (`BiosDisk`, `QosFs`) | the disk from sector 0 | the disk from the partition's start (a base added to every read); `BootInfo` gets the partition's first sector for QKernel |
| QKernel's `fs` | the boot file system is the ATA disk whose sector 0 holds one with `QKernel` | the partition starting at `BootInfo`'s first sector (through `ata`'s partitions), on the disk that has it |
| `ata` | never writes sector 0 of a disk | also never the boot file system's own first sector (its boot sector) |

Without a partition table (the images as they are now) everything works
as before: the partition's start is 0.

## The FAT32 partition

At boot `fs` looks for a FAT32 partition on the boot disk (`ata`'s partitions:
type `0x0B`/`0x0C`, or found by opening it, as `find_fat_volume` does now) and
mounts it at one path for every program. Paths under it go to the FAT volume
(`fat32.cpp`, which reads and writes already: `Docs/Fat32.md`); everything
else stays on the QOS file system. The test mode (a FAT volume on another disk
serving every path instead of the QOS file system) stays, for the test images.

The other mounts (`Docs/FsLayers.md`) are per program and opt-in, and
their layers are in memory. This one is the same for every program and
present from boot.

## Step 1, built: the data partition with QOS at sector 0

Booting from a partition isn't needed for the data partition. QOS's file
system stays at sector 0 as now and boots as now, and sector 0 has an
MBR's layout (`Src/boot.asm`; the layout before is `Src/boot_legacy.asm`,
not built): QOS's boot code in bytes 0-439 (NASM fails if it grows past
them), the disk signature (440-443), the partition table (446-509),
`0xAA55`. The image leaves signature and table empty: they are the
disk's, written when one is made, and updates keep them (`probe.py
--flash` writes from sector 1 and compares only the boot code). A disk's
table has two entries:

| Entry | Sectors | Status, type | What |
|---|---|---|---|
| 1 | 1 – 65535 | active, `0x7F` (an experimental OS's) | QOS's file system, all it can reach (its sector numbers are 16 bits); QOS still boots from sector 0 and doesn't read this entry: it tells other tools the space is taken |
| 2 | 65536 – | `0x0C` (FAT32, LBA) | the data |

`ata` reads that table like any other ("ata: disk 0: MBR, 2 partitions").

- `fs` (`disk.cpp`, `mount_data_partition`): at boot, the first FAT
  partition of the boot disk that starts past the QOS file system's reach
  is opened (`fat_files::OpenedVolume`) and mounted at `data` for every
  program (`mounts::mount_for_everyone`, the FAT layer `fat_layer.cpp`;
  `Docs/FsLayers.md`). One line says so: "fs: data: FAT32 on disk 0,
  partition at sector 65536, label QOSDATA, ...". Without a table or
  such a partition nothing changes.
- `tools/make_data_disk.sh` makes `Output/disk.img`: `Output/qos.img` at
  sector 0, a FAT32 partition of `DATA_MB` (64) from sector 65536 with
  `hello.txt`, a random disk signature and the two entries. Run again
  after a build it writes only the QOS part (and signature and entries,
  the signature kept): the data stays.
  `FRESH=1` makes the data partition anew. `IMG=Output/disk.img ./run.sh`.
- Tested in QEMU (and `tools/tests/partitions.sh`, case `data`: the
  table as sfdisk reads it): `data/hello.txt` read, a file written there and read
  back on the host with mtools, `bin/ls` lists `data` in the root and its
  files; the plain image boots without `data`; the FAT test mode
  (`FAT=Output/qos_fat32.img`) works as before.

## Images, running, updating

- **A partitioned image:** a script (say `tools/make_disk.sh`) makes
  `Output/disk.img`: the MBR, partition 1 written from `Output/qos.img`,
  partition 2 formatted FAT32 (`sfdisk`, `mkfs.fat --offset`). `qosfs`
  keeps working on `Output/qos.img` (the volume) as now.
- **Running:** `IMG=Output/disk.img ./run.sh`.
- **Updating QOS:** only partition 1 is written: `tools/probe.py --flash`
  writes the volume through `ata::write_partition` instead of from the
  disk's sector 1, so the FAT32 data stays.
  To change some parts of a machine without losing the files put there
  since its last flash, `tools/flash_parts.sh PART...` reads QOS's part
  back from it first (`probe.py --pull`), puts the built parts into that
  copy and flashes it (the E-350 by default).

## Getting the E-350 there

Done (2026-12-09): its SSD has the layout of `Output/disk.img`, QOS from
sector 0 (entry 1, sectors 1-65535) and a 64MB FAT32 data partition from
sector 65536 (entry 2), mounted at `data`. `ata`'s `write` refuses sector
0, and the E-350 boots USB sticks only through UEFI, so it got a stopgap:
`ata::write_boot(disk, data)` (modules only) writes sector 0 and
flushes, reached through `probe::disk_write_boot` (groups 0 to 2) and
`probed`'s `qos.disk_write_boot`. Two flashes, each small:
`tools/probe.py 192.168.4.109 --flash Output/ports/e350.img --disk 4
--model "OCZ VERTEX PLUS"` (QOS, about 11MB, as always), then
`--data-partition DISK_IMAGE` with a disk image of `make_data_disk.sh`
(`DISK=Output/ports/e350_disk.img FRESH=1`): only its second partition,
without the zero sectors at its end (about 1MB), written and read back,
then its sector 0 last, after checking the boot code is the disk's
already, and a restart. Later `--flash`es keep the disk's signature and
table.

Since 2026-12-16 the data partition is the rest of the SSD: 111.7GB
(`DATA_MB=114441`, sectors 65536 to 234440703), in clusters of 32KB
(`make_data_disk.sh` picks them by size: 512 bytes below 512MB, 4KB below
8GB), so its two FATs take 14MB each. The disk image is sparse (78MB on the
host); the files that were there were copied into it with mtools first.
`--data-partition` now sends the partition up to its last cluster in use, in
pieces of 8MB, and the machine writes the pieces that are all zeros itself:
14 s. 32-bit sector numbers (`ata::read`, the MBR, FAT32) reach 2TB.

`tools/probe.py HOST --put FILE data/NAME` copies a file there and compares
it: 100MB in 32 s on the E-350. (Or with
`ssh HOST 'cat > /data/NAME' < FILE`.)

## Open questions

1. **The MBR's code:** QOS's own (a new `Src/mbr.asm`, small: find the
   active entry, load it, jump), or an existing one (Syslinux's
   `mbr.bin`, which GRUB and most installers would also accept). Either
   way the boot sector must then also work when GRUB chainloads it
   (`chainloader +1`), which follows the same convention.
2. **Where the boot sector gets its partition's start:** from `DS:SI`
   (needs an MBR that follows the convention; some don't set it), or
   from a field in the boot sector written when the disk is made (always
   there; must be rewritten if the partition moves), or both, the field
   as fallback.
3. **The mount point's name:** `data` for now (one constant,
   `DATA_POINT` in `disk.cpp`). Later, at the end: mounting by a
   predictable name per disk and partition, every FAT partition found
   under `mnt` (for example `mnt/ata0p2`, `mnt/sata1p3`: the disk's kind
   and number, then the partition's), so a volume's path doesn't depend
   on what else is attached.
4. **Which FAT32 partition:** the first FAT partition of the boot disk,
   the partition right after QOS's, or one marked some way (a label).
5. **The first partition's size:** exactly the volume (11MB now, grows
   with every program), or a fixed 32MB (the format's limit), so updates
   never move partition 2.
