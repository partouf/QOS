# NVMe disks

The goal: QOS reads, writes, installs onto and starts from NVMe disks, with a driver in a package of
its own, `driver-nvme`.

**Built (2026-12-31): reading.** QOS lists NVMe disks and their partitions, mounts their volumes read-only
(also from `etc/mounts.conf` at boot), shows their health (`smartctl`), and starts from one, with its own volume then
only read. Every change is refused (`mkfs`, `fdisk`, the installer say so). Not yet: writing, so no installing either.

## What we know

**From a real disk:** this build machine's Samsung SSD 960 EVO 250GB (`144d:a804`) in an ASUS PRIME
Z370-P (BIOS 0601), read out through Linux:

| Question | Answer there | So |
|---|---|---|
| Can a BIOS start from NVMe? | Very likely here: the machine runs in BIOS mode, and the disk has an MBR with an active Windows system partition, as Windows makes it for a BIOS start. Not tried | no UEFI needed on a board like this |
| Where are its registers? | `0xF7100000`, 16KB | below 4GB: `map_device` can map them as it is |
| Sector size | 512 bytes | fits QOS directly |
| Largest transfer | 2MB | our 64KB commands always fit |
| Write cache | yes | `flush()` has to send Flush |
| Namespaces | 1 | one disk |
| Interrupts | Linux uses 8 MSI-X vectors | not needed: we poll |
| Known faults | Linux: this model can drop off the bus on two ASUS boards (B350M-A, Z370-A) when the host switches its automatic power saving on | we never switch that on |

**From QEMU:** started from `-device nvme`, SeaBIOS and stage 2 load everything from the disk; the boot
code needed only the line that loads the driver.

## The design

**The module `nvme`** (`Src/modules/nvme/`), in `DRIVERS`, table `pci_class("NVMe", 0x01, 0x08, 0x02)`:

| File | What |
|---|---|
| `registers.h` | the registers, a 64-byte command, a 16-byte completion |
| `ring_pair.cpp` | a submission and a completion ring: a command in, doorbell, wait for the completion's phase bit, its status |
| `controller.cpp` | off, admin rings, on; Identify; a pair of rings for reading; started again after no answer |
| `identify.cpp` | pure: model, largest transfer, size and block size from Identify's bytes |
| `transfer.cpp` | pure: a request as commands of whole blocks, a buffer's pages as PRP entries |
| `disks.cpp` | the controllers found through `pci`, each namespace given to `ata` |
| `nvme_module.cpp` | `init`, the export `count` |

One command at a time per controller, polled, 64KB through a buffer from `allocate_dma`, a lock per controller:
as `AhciPort`.

**In `ata`:** `ata::add_disk(functions)`, for modules only: a struct of function pointers and a context (as
`display::Card`), kept as a `Drive` at the next free number; its partition table is read at once.
Cache, partitions, `fs`, `mkfs`, `fdisk`, `mount` and the installer then work with it unchanged.

**Starting from it:** stage 2 loads `mods/nvme` between `ata` and `fs`; without the file it goes on
(`load_boot_file` does that already). QKernel installs them in that order, so the disk is there when `fs`
looks for the root and reads `etc/mounts.conf`. Stage 2 now has 174 bytes left of its 11 sectors.

## Each limit, solved

| Limit | What is done |
|---|---|
| Disks with 4096-byte sectors | reading built, partition tables too, read and changed (they count in those blocks: `Docs/Partitions.md`); writing to do, as `ata`'s `logical_sectors.h` does it for SATA: the driver takes 512-byte requests: whole blocks directly, parts by reading the block, changing it in the buffer and writing it back, under the controller's lock |
| Registers above 4GB | built: `memory::map_device` reaches what the processor can address (`frames::end_of_reach`) |
| Largest transfer smaller than 64KB | built: commands cut to `MDTS` |
| No MSI-X in QOS | built: polled; the drive's interrupts stay masked |
| `pkg remove driver-nvme` on a machine that starts from it | `ata::driver(disk)` says which module drives a disk; `pkg` refuses to remove the module of the root's disk |
| SMART | built: `ata::Report::NVME_HEALTH` (log page 2: temperature, spare, wear, unsafe shutdowns, media errors), shown by `smartctl` |
| Unsafe shutdowns counted at a restart | the driver tells the drive (`CC.SHN`) after the last flush of `sbin/reboot` |
| A drive that stops answering | built (no way found to try it in QEMU): time limit, controller reset, queues again, the command once more; then the error to the caller |
| FAT volumes made with 4096-byte sectors | `fs` refuses them (FAT with 512-byte ones works, ext4 always); to do in its FAT code |
| A BIOS that can't start from NVMe | QOS on another disk or stick, `/data` on NVMe; `Docs/Uefi.md` for the rest |

## Steps

1. **Reading:** done. `tools/tests/run.sh nvme`, `tools/tests/partitions.sh`; in QEMU, files on ext4 volumes made by
   Linux read back with the same SHA-256: 512-byte blocks, 4096-byte blocks with GPT and `mdts=1`, two
   namespaces on one controller, registers at `0x7000000000`; QOS started from NVMe; a read error reported, the
   other files still read.
2. **This machine's own drive, read only:** done (2026-12-31, the Samsung 960 EVO, QOS in memory from the GRUB menu,
   `sudo tools/grub_install.sh IMAGE`): the model, size, MBR signature and three partitions as Linux gives them, the
   health report, and the first 1024 MB with the same SHA-256 as in Linux (`disksum`, a test program), at 1302 MB/s.
   It holds Windows: it is never written, nor given `allow_writes`, in a later test either.
3. **Writing:** Write and Flush, `mkfs`, the ext4 change tests, QEMU stopped during writing, a 4096-byte disk
   checked with Linux's `e2fsck`.
4. **Installing:** (starting is done) the installer onto an NVMe disk in QEMU, its restart.
5. **The package:** `driver-nvme`, `pkg` refusing to remove the root's driver, the shutdown notice.
6. **A real disk written to:** a spare SSD, or a rented server with NVMe.
7. **Speed:** measured with `data/test/fatbench` against AHCI on the same machine. Then, if it pays, larger
   commands (up to 2MB here).

Steps 1, 3, 4 and 5 are done in QEMU alone; 2 needs this machine restarted once, 6 a disk that may be erased.
