# NVMe disks: the plan

QOS reads, writes, installs onto and starts from NVMe disks, with a driver in a package of its own,
`driver-nvme`. Not built yet (2026-12-31).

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

**From QEMU:** started from `-device nvme`, SeaBIOS and stage 2 load QKernel, `pci`, `ata`, `fs` and
the keys from the disk; QOS only stops when `fs` finds no disk. The boot code needs no change but the
line that loads the driver.

## The design

**The module `nvme`** (`Src/modules/nvme/`), in `DRIVERS`, table `pci_class("NVMe", 0x01, 0x08, 0x02)`:

| File | What |
|---|---|
| `registers.h` | registers (`CAP` 0x00, `CC` 0x14, `CSTS` 0x1C, `AQA` 0x24, `ASQ` 0x28, `ACQ` 0x30, doorbells from 0x1000, `CAP.DSTRD` apart), a 64-byte command, a 16-byte completion |
| `controller.cpp` | found through `pci`; off, admin queues, on; Identify; a pair of queues for reading and writing; reset after an error |
| `queue.cpp` | a command in, doorbell, wait for the completion's phase bit, its status |
| `identify.cpp` | pure: model, `MDTS`, write cache, size and sector size from Identify's bytes (host test) |
| `page_list.cpp` | pure: a buffer's pages as PRP entries (host test) |
| `namespace_disk.cpp` | a namespace as a disk: `read`, `write`, `flush`, `report` |
| `nvme_module.cpp` | `init`: every controller, each namespace given to `ata` |

One command at a time per controller, polled, 64KB through a buffer from `allocate_dma`, a lock per controller:
as `AhciPort`.

**In `ata`:** `ata::add_disk(functions)`, for modules only: a struct of function pointers and a context (as
`display::Card`), kept as a `Drive` at the next free number; its partition table is read at once.
Cache, partitions, `fs`, `mkfs`, `fdisk`, `mount` and the installer then work with it unchanged.

**Starting from it:** stage 2 loads `mods/nvme` between `ata` and `fs`; without the file it goes on
(`load_boot_file` does that already). QKernel installs them in that order, so the disk is there when `fs`
looks for the root. Room in stage 2: 215 bytes, for one call and one name.

## Each limit, solved

| Limit | What is done |
|---|---|
| Disks with 4096-byte sectors | the driver takes 512-byte requests: whole blocks directly, parts by reading the block, changing it in the buffer and writing it back, under the controller's lock |
| Registers above 4GB | `device_memory::map` refuses them by one condition; frame numbers and `map_device`'s arguments reach further already. The condition becomes what the processor can address |
| Largest transfer smaller than 64KB | commands cut to `MDTS` |
| No MSI-X in QOS | polled; the drive's interrupts stay masked |
| `pkg remove driver-nvme` on a machine that starts from it | `ata::driver(disk)` says which module drives a disk; `pkg` refuses to remove the module of the root's disk |
| SMART | `ata::Report::NVME_HEALTH` (log page 2: temperature, spare, wear, unsafe shutdowns, media errors), shown by `smartctl` |
| Unsafe shutdowns counted at a restart | the driver tells the drive (`CC.SHN`) after the last flush of `sbin/reboot` |
| A drive that stops answering | time limit, controller reset, queues again, the command once more; then the error to the caller |
| A BIOS that can't start from NVMe | QOS on another disk or stick, `/data` on NVMe; `Docs/Uefi.md` for the rest |

## Steps

1. **Reading:** the module, `ata::add_disk`, `hardware`. QEMU: `partitions` right, an ext4 volume made by Linux
   mounted and its files compared; `logical_block_size=4096`, `mdts=1`, two `nvme-ns`.
2. **This machine's own drive, read only:** QOS from the GRUB menu (`tools/grub_install.sh`, installed here before) runs in memory, and
   `ata` then refuses every write to the machine's disks. It has to show the 960 EVO, its three partitions and
   its health. It holds Windows, so it never gets `allow_writes`.
3. **Writing:** Write and Flush, `mkfs`, the ext4 change tests, QEMU stopped during writing, a 4096-byte disk
   checked with Linux's `e2fsck`.
4. **Starting and installing:** stage 2's line, the installer onto an NVMe disk in QEMU, its restart.
5. **The package:** `driver-nvme`, `pkg` refusing to remove the root's driver, `smartctl`, the shutdown notice.
6. **A real disk written to:** a spare SSD, or a rented server with NVMe.
7. **Speed:** measured with `data/test/fatbench` against AHCI on the same machine. Then, if it pays, larger
   commands (up to 2MB here).

Steps 1, 3, 4 and 5 are done in QEMU alone; 2 needs this machine restarted once, 6 a disk that may be erased.
