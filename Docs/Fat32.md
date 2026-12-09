# FAT32

FAT32 in the module `fs`, next to FAT16 (`Docs/Fat16.md`) and kept apart from it: `Src/modules/fs/fat32.h` and `fat32.cpp` (namespace `fs::fat32`) are FAT32 only, `fat16.h`/`fat16.cpp` FAT16 only. What the two share is format-independent and lives once, in `fat_entries.h`/`fat_entries.cpp` (namespace `fs::fat`): the 32-byte directory entry, long names (VFAT), 8.3 names, and `EntryCollector`, which turns a directory's slots into the entries `fs` shows. `fs` uses either kind through `fat::Volume` (`fat_volume.h`). The reference is Microsoft's FAT specification (fatgen103).

## What makes it FAT32

| | FAT16 (`fat16.cpp`) | FAT32 (`fat32.cpp`) |
|---|---|---|
| Which | 4085–65524 clusters | 65525 clusters or more (the count decides, nothing else); the BPB has `BPB_RootEntCnt` 0 and `BPB_FATSz16` 0 |
| Boot sector | BPB with the FAT12/16 extension (62 bytes) | BPB with the FAT32 extension (90 bytes): `BPB_FATSz32`, `BPB_ExtFlags`, `BPB_FSVer` (0), `BPB_RootClus`, `BPB_FSInfo`, `BPB_BkBootSec` |
| FAT entries | 16 bits; `0xFFF8`–`0xFFFF` end a chain | 32 bits of which the low 28 count; `0x0FFFFFF8`–`0x0FFFFFFF` end a chain; the high 4 bits are reserved and kept when an entry is written |
| Root directory | a fixed area after the FATs, a fixed number of entries: `create` fails when it is full | a cluster chain from `BPB_RootClus`, like any directory: it grows by a cluster when full |
| First cluster of a file | `DIR_FstClusLO` (the field at offset 20 is ignored: OS/2 kept extended attributes there) | `DIR_FstClusHI` and `DIR_FstClusLO` (`EntryCollector{true}` combines them; `update_entry` writes both) |
| FAT copies | every copy written, the first read | mirrored (the usual case): the first read, every copy written; `BPB_ExtFlags` bit 7 set: only the active copy (bits 0–3) read and written |
| Free space | found by scanning the FAT | the same, starting at the FSInfo sector's next free cluster; its free count is set to unknown (`0xFFFFFFFF`) before the first change to the FAT of a session, which the specification allows: it is never wrong, and Linux and Windows count again |

`check_boot_sector` refuses: no `55 AA` or jump; sectors other than 512 bytes; a FAT16-style BPB (`OTHER_KIND`); sectors per cluster not a power of two or more than 32KB per cluster, no reserved sectors, no FATs, no FAT size, `BPB_FSVer` not 0, a bad media byte, an active FAT beyond the copies (`BAD_FIELD`); fewer than 65525 clusters (`OTHER_KIND`); more than fit 28 bits, a FAT too small for every cluster, a root cluster outside the data (`BAD_FIELD`); a volume bigger than its disk or partition (`PAST_THE_END`). The FSInfo sector is used only if its signatures are right.

Everything else is as on FAT16, and deliberately the same: the write order (data, then the FAT, the directory entry's size last), one write at a time under `write_lock_`, reads without a lock, 8.3 names only when creating or renaming (long names are read), the clock not yet read (dates 1980-01-01).

## Finding a volume

`fs` (`find_fat_volume` in `disk.cpp`) goes through every disk but the boot disk, using what `ata` found (`Docs/Partitions.md`): the whole disk if it has no partition table, else each partition, MBR or GPT, in order. At each it tries `fat16::Volume::open`, then `fat32::Volume::open`; the first that opens serves every path from then on, as for FAT16 (`Docs/Fat16.md`, "Serving from it"): `fs: files from FAT32 on disk 1, partition at sector 2048, label QOSGPT32, 82580 clusters of 512 bytes`. A GPT "Microsoft basic data" partition with FAT32 (as Windows and Ubuntu make one) is found like any other.

## Tests

`tools/make_fat32.sh` makes the images (sparse; the test files are FAT16's, `tools/fat_test_files.sh`, contents included):

| Image | |
|---|---|
| `Output/fat32.img` | 40MB, no partitions, clusters of 512 bytes |
| `Output/fat32_mbr.img` | an MBR, one partition of type `0x0C` from sector 2048 |
| `Output/fat32_gpt.img` | a GPT, one "Microsoft basic data" partition from sector 2048 |
| `Output/qos_fat32.img` | 160MB, clusters of 2KB, QOS's own files and the test files |
| `Output/qos_fat32_small.img` | about 34MB, clusters of 512 bytes, about 100KB free (for `fattest fill`) |

Results (QEMU, `FAT=image ./run.sh`, `bin/fattest` from a temporary line in `mods/startup`, which the image must contain: build it before making the images):

- `qos_fat32.img`: QOS boots with its modules and programs from FAT32; `fattest`: 93 checks, 0 failed (the same as on `qos_fat16.img`). Afterwards `fsck.fat -n` finds the volume consistent (both FATs equal, no lost or shared clusters); its only remark is the free count set to unknown ("Free cluster summary uninitialized"), which `fsck.fat -a` fills in.
- `qos_fat32_small.img`: `fattest fill fill.bin`: 101888 bytes until full, 8 checks, 0 failed (filled, removed, filled again to the same size); `fsck.fat` agrees it is full.
- `fat32.img`, `fat32_mbr.img`, `fat32_gpt.img`: found on the whole disk, in the MBR partition and in the GPT partition.
- FAT16 after the split: `fattest` 93 checks, 0 failed on `qos_fat16.img`, `fattest fill` 8 checks on `qos_fat16_small.img`, `fsck.fat` clean.

Writing goes through `fs`'s flushes (two per growing `fs::write`, `Modules.md`) and the disk log, so `fattest` takes several minutes with the log on COM1.

## Not yet

- Serving FAT next to the QOS volume: done for the boot disk's data partition, mounted at `data` (`Docs/PartitionedDisk.md`); the test mode (a FAT disk serving every path instead of the QOS volume) stays for these images. Naming more volumes: still open (`Docs/Partitions.md`). Until then a FAT32 partition on another disk (a copy of a real one included) replaces QOS's files, and QOS can only boot from it if it holds `mods/`.
- Keeping FSInfo's free count right instead of setting it to unknown (counting the free clusters when opening, and writing FSInfo with every change: one more sector per allocation).
- Writing long names, directories (`mkdir`), times; the backup boot sector is never written (nothing changes the boot sector).
