# Partitions

How QOS reads partition tables and gives raw access to a partition. The formats themselves (MBR, EBRs, GPT, the protective and hybrid MBR) are summarised in `Docs/references/MbrAndGpt.md`, after the UEFI specification 2.10 chapter 5 and EDK2's reader.

What exists: every disk's table is read once when the module `ata` starts; the partitions are listed through `ata`'s exports (and `bin/partitions`, which also lists the free space between and after them: gaps of 1MB or more, within the area a table leaves for partitions, past sector 0 on MBR and between the GPT's own sectors at both ends), and modules can read and write the sectors of one partition, bounded by it. `fs` finds its FAT volumes through these (`Docs/Fat32.md`, `Docs/PartitionedDisk.md`).

## The reader

`Src/modules/ata/`, plain C++ with standard headers only (the host tests build it unchanged), read only:

| File | Contents |
|---|---|
| `partition_table.h` | the interface: `partition_table::read(reader, out)` → `Table` (scheme, count, flags, MBR disk signature, GPT disk GUID) and the `Partition`s in `out`; `SectorReader` (where the sectors come from; 64-bit sizes and sector numbers, so a GPT on a disk past 2TB is checked against its real size) |
| `partition_table.cpp` | which scheme sector 0 says, the `Collector` (bounds, overlaps, room) |
| `mbr.cpp` | the four entries, the EBR chain |
| `gpt.cpp` | the headers, the entry arrays, the backup |
| `crc32.h`, `crc32.cpp` | CRC-32 (reflected 0xEDB88320), fed in pieces |
| `partition_formats.h` | what the three share |

**Which scheme** (sector 0 decides):

- No `55 AA`, or an entry whose status is neither `0x00` nor `0x80`: no table.
- An entry of type `0xEE` starting at sector 1 (protective MBR): GPT. Other used entries next to it make it a hybrid MBR (flag `HYBRID_MBR`); the GPT counts, as on Linux. Neither GPT copy valid: no table (`GPT_INVALID`).
- A file system from sector 0: an x86 jump plus a FAT BPB that makes sense (bytes per sector 512–4096 and a power of two, sectors per cluster a power of two, reserved sectors, 1 or 2 FATs, a media byte), or `NTFS    ` / `EXFAT   ` at offset 3: no table. Their boot code lies where the entries would be.
- Otherwise MBR if an entry is used (type and size not 0). Four empty entries count as no table: the bare QOS image (`Output/qos.img`) has exactly that (its boot sector ends in `55 AA`). A QOS disk made by `tools/make_data_disk.sh` has a real MBR in the same sector: QOS's boot code, the disk's signature, entry 1 QOS's file system (sectors 1-65535, active, `0x7F`), entry 2 the FAT32 data partition (`Docs/PartitionedDisk.md`; the case `data` in `tools/tests/partitions.sh`).
- A real MBR wins over a stale GPT backup at the end of the disk: without the `0xEE` entry nothing looks for a GPT.

**MBR**: entries 1–4 keep their number by place (a gap stays a gap: sfdisk's numbering). An extended entry (`0x05`, `0x0F`, `0x85`) is followed as a chain of EBRs: entry 1 of an EBR is a logical partition (start relative to that EBR), entry 2 the next EBR (start relative to the extended partition's first sector); an empty entry 2 ends it. Logical partitions are numbered 5, 6, ... in chain order, flagged `LOGICAL`, and must lie within their extended partition. The extended partition itself is a container and isn't listed. The chain stops (`EBR_CHAIN_BROKEN`) at an EBR without `55 AA` or outside the extended partition, at a next EBR that isn't further on (a loop), or after 128 EBRs.

**GPT**: the primary header at sector 1 is valid when its signature is `EFI PART`, its size 92 to 512 bytes, its CRC right (computed with the field zeroed), MyLBA 1, FirstUsable ≤ LastUsable within the disk, the entry size 128, 256 or 512 bytes, 1 to 1024 entries, and the array within the disk; then the array's CRC must match. A good primary is used, and its backup (at AlternateLBA) checked the same way: missing or bad gives `GPT_BACKUP_BAD`. A bad primary: the backup at the last sector, if valid, gives the partitions (`GPT_FROM_BACKUP`). Nothing is restored: the reader never writes. Entries with a zero type GUID are unused; the rest are numbered by their index + 1, their name (UTF-16) kept as ASCII with `?` for other characters.

**Every scheme**: a partition must lie within the disk (an MBR partition from sector 1 on, a logical one within its extended partition, a GPT one within FirstUsable..LastUsable) and overlap none taken before it; otherwise it is skipped (`ENTRIES_SKIPPED`), as EDK2 does. At most 128 are kept (`TRUNCATED`).

## In the module ata

- `partition_map.h/.cpp`: `PartitionMap::read(disk, drive, cache)` for every disk in `init()`, through the block cache; kept on the heap and read only afterwards, so no lock. A table changed later is seen at the next boot.
- Logged on COM1: `ata: disk 6: GPT, 4 partitions` (and what was unusual: `, the primary GPT is bad: from the backup`, ...), then a line per partition: `ata: disk 6 partition 1: sectors 2048+16384, "EFI system", type C12A7328-F81F-11D2-BA4B-00A0C93EC93B` or `ata: disk 5 partition 5: sectors 61440+12288, type 0x00000083, logical`.
- Exports (`qos/modules/ata.h`), partitions numbered by index 0..count-1 in table order:
    - `ata::table(disk, Table &)`: scheme (`ata::Scheme::NONE`, `MBR`, `GPT`, an enum class), count, flags, MBR signature, GPT disk GUID, and the disk's whole size in sectors (64-bit; `ata::sectors` stops at 0xFFFFFFFF, what commands reach). Open to programs.
    - `ata::partition(disk, index, Partition &)`: first sector, sectors, GPT type and unique GUIDs, attributes, name; MBR type, `PARTITION_ACTIVE`, `PARTITION_LOGICAL`; the usual number. Open to programs. Both structures have one layout in 32- and 64-bit code (104 and 40 bytes).
    - `ata::read_partition(disk, index, lba, count, buffer)` and `ata::write_partition(...)`: `lba` counted from the partition's first sector, 64-bit (a partition may be bigger than 2TB; exported as two 32-bit halves, since export arguments are at most 32 bits: the inline overloads in `ata.h` take a `std::uint64_t` and split it); refused if any sector lies past its end, or the index doesn't exist; then as `ata::read`/`write` (through the cache, events, `ata::flush(disk)` for the medium), with the full sector number: AHCI reaches every sector (48-bit LBA), IDE the first 2^28. Modules only.
    - `qos::format_guid(guid, text)` (`qos/guid.h`, `Src/cpp/common/guid.cpp`): GPT's mixed-endian bytes as `C12A7328-F81F-11D2-BA4B-00A0C93EC93B`.
- `bin/partitions` (`Src/user/partitions/`): every disk with its table and partitions, type names for the common MBR types and GPT GUIDs; `-v` adds the GUIDs and attributes.

## Tests

- `tools/tests/run.sh partitions` (host, sanitizers): tables built in memory for what tools won't make: the CRC check value, MBR entries overlapping or past the end, an invalid status, NTFS from sector 0, a partition over sector 0, EBR loops and chains leaving their extended partition or missing `55 AA`, GPT entries outside the usable area, overlapping or ending before they start, non-ASCII and 36-character names, more partitions than room, `0xEE` not at sector 1 (19 checks).
- `tools/tests/partitions.sh` (host, needs `sfdisk`, `sgdisk`, `mkfs.fat`): images made with the real tools, read by `partitions_dump` and compared with `sfdisk -J`: MBR with logical partitions, MBR with a gap, GPT, GPT with the primary header or array damaged, the backup destroyed, both destroyed, a hybrid MBR (`sgdisk -h`), a real MBR over a stale GPT, FAT from sector 0, the QOS image, a disk of `make_data_disk.sh`, zeros (13 images).
- Real disks (done by hand): a PC's tables (a 1TB and a 4TB GPT disk with their first 34 and last 33 sectors, a 2TB and a 500GB MBR disk, an NVMe MBR) as sparse images of the disks' full size (`truncate -s`, the dumps at the start and the end): `partitions_dump` and `sfdisk -J` agree on every one, also with the primary header destroyed (the backup's entries) and with the backup destroyed; in QEMU on AHCI ports the same tables, and the temporary test wrote the first and last sector of each disk's last partition, the 4TB disk's at sector 7,814,033,407 (past 2^32) included, and exactly there on the host.
- In QEMU (done by hand): the test images attached as more disks (`./run.sh -- -drive file=Output/tests/partition_images/mbr.img,format=raw,if=ide,index=1 ...`, with `--ahci` as AHCI ports); the log and `bin/partitions` show the tables; a temporary test in `mods/startup` wrote the first and last sector of a partition through `write_partition`, read them back, saw writes past the end refused, and on the host exactly those two sectors had changed, on IDE and on AHCI.

## Not yet

- More volumes: `fs` mounts the boot disk's data partition at `data` (`Docs/PartitionedDisk.md`); other FAT partitions next to it, and how programs name them, are still open.
- Writing tables (creating or changing partitions, restoring a damaged primary GPT from the backup).
- Re-reading a table after it changed, sector sizes other than 512 bytes (4Kn disks). `ata::read`/`write` on a whole disk still take 32-bit sector numbers (`ata::sectors` stops at 0xFFFFFFFF; `Table::disk_sectors` is the whole size); the partition exports reach everything.
