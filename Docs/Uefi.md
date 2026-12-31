# UEFI: an alternative loader (plan, nothing built)

**The user's choice (2026-12-31):** QOS boots through the BIOS. The providers we use offer it, and
there is little reason to leave it. This plan is kept for a machine that has no BIOS boot (no
CSM); the UEFI loader would come next to the BIOS one, which stays as it is.

From reading the code, GRUB's source and the Multiboot2 specification; nothing was tried.

## What ties QOS to the BIOS

Only the way to QKernel: the boot sector, stage 1 and stage 2 (`Src/cpp/stage2/`) read the disk
(INT 13h) and the memory map (INT 15h) through the BIOS, and memdisk on the CD emulates a
BIOS disk. QKernel makes no BIOS calls. It is entered at `0x100000` in 32-bit protected
mode, interrupts off, the flat segments of stage 1's GDT, `EAX` = `const BootInfo *`
(`qos/abi/boot_info.h`). A loader that provides that is enough, but for these:

| What | Now | With UEFI |
|---|---|---|
| Files | stage 2 reads QKernel, `pci`, `ata`, `fs` and `etc/trusted_keys` | the same from the QOS volume in memory: `qos::storage::QosFs` on a `BlockDevice` over memory |
| Volume on the CD | memdisk; `ram_disk_address`, `ram_disk_sectors` | the same two fields, filled in by the loader |
| Memory map | E820, at most 32 ranges | converted from the loader's; UEFI may have more ranges: join neighbours, raise `MEMORY_MAP_MAX` |
| ACPI | `find_rsdp()` searches the EBDA and `0xE0000` | the RSDP's address from the loader, a new field in `BootInfo` |
| Screen | VGA text at `0xB8000` (`common/vga.cpp`, `channels`) | a picture the firmware set up: address, size, pitch, pixel format, new fields in `BootInfo` |
| Font | `channels::font` copies the VGA's | not there: a font of our own, in the code |

QKernel's first 4MB must be free RAM where it and the boot files go (`0x100000`-`0x400000`),
also the page at `0x8000` for starting the other cores and the stack below `0x9FC00`. The
loader checks that in the memory map and says so if not.

## The loader: two forms

| | A. Multiboot2, started by GRUB | B. A UEFI program (`.efi`) |
|---|---|---|
| Gets the volume, memory map, RSDP, picture | from GRUB, ready made | itself, from UEFI's services |
| Mode it starts in | 32-bit protected mode, what QKernel wants | 64-bit; it has to go back to 32-bit before QKernel |
| Work | least | more: UEFI's interfaces, a PE file, `ExitBootServices` |
| GRUB | needed | not needed; can start it for a menu |
| Secure Boot | must be off | possible, through `shim` |

**Why A doesn't work with Secure Boot:** GRUB then has `shim` check a Multiboot kernel, and `shim`
only accepts signed PE files; Multiboot modules it refuses ("prohibited by secure boot
policy"; `grub-core/kern/efi/sb.c`).

**Secure Boot with B:** `shim`, signed by Microsoft and taken from a distribution, starts a
loader signed with a key of ours, which the user approves once on each machine (on `shim`'s own
screen). It then has to check QKernel itself, with our own signatures (`Docs/Signing.md`), or the
chain ends there.

## Steps

1. **The loader:** A or B, on COM1 first (QEMU with OVMF), up to the login on a serial log.
   With it: `BootInfo`'s new fields, the memory map, the RSDP.
2. **The picture:** letters for the boot messages in place of VGA text (`vga_print`'s cells), the
   font, and a small driver that hands the firmware's picture to the terminals
   (`display::add_card`, `channels::use_picture`, as `bochsvga` does). The largest step. Of use on
   BIOS machines too, with a VBE mode (`Docs/Graphics.md`).
3. **The CD:** a UEFI boot image next to the BIOS one, in the same ISO (`grub-mkrescue` makes both
   when GRUB's `x86_64-efi` files are installed).
4. **The installed disk:** a small FAT partition (type `0xEF` in the MBR, which UEFI reads as well as a GPT)
   with the loader as `EFI/BOOT/BOOTX64.EFI`; the QOS volume can stay at sector 0. The loader
   reads the volume from the disk (A: GRUB's block lists, `(hd0)0+COUNT`); QKernel then drives
   the real disk through `ata`. The same disk still boots through the BIOS.
   `sbin/update` doesn't have to touch the partition: QKernel stays on the QOS volume.
5. **Secure Boot,** if wanted: `shim`, our key, checking QKernel in the loader (B only).

**Tests:** QEMU with OVMF (`/usr/share/OVMF`, also a Secure Boot version), the CD and the disk each
through BIOS and UEFI; then a real machine. **Not known yet:** whether the low addresses above are free on real UEFI machines, whether
one without CSM has everything else QKernel uses (PIT, PS/2 keyboard; else USB), disks on NVMe, for
which QOS has no driver.

## Open choices

1. A or B; A first and B later shares everything but the loader itself.
2. The font: which one, and its licence.
3. Whether Secure Boot matters at all; if not, A is enough.
