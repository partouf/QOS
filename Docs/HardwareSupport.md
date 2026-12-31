# What hardware a machine has, and which modules it needs

Built (2026-12-30): `bin/hardware` says which of a machine's devices QOS drives and
which it can't. **Every driver is a package of its own** (`driver-bce`, `driver-usb`, ...).
The installer leaves out those whose device the machine hasn't got; one that is
needed later is installed with `pkg`. Only the network drivers are always on the disk,
and `netmod` enables the one for a card.

**The user's choices:** no modules for devices a machine hasn't got, not on its disk
either, network drivers included; separate packages, installed on demand. (A first version
kept all files and switched modules off: rejected.) Since 2026-12-31 the network drivers are
the exception, after an upgrade left a machine without its driver and so without a way to
fetch it: all four stay on the disk, and a command enables or disables one. Only they:
with a network everything else can be fetched. Nothing is enabled by itself: whoever is at
the machine, or at its remote console, can type the command.

## Using it

    hardware        each device with its module, the package with its driver, or "no driver"
    hardware -a     also bridges and the like, which need no driver
    hardware -m     the modules, with everything each one drives

    sudo pkg install driver-hdaudio     then sudo reboot
    sudo pkg remove driver-hdaudio

    netmod                      the network drivers: enabled or not, for a card here or not
    sudo netmod enable e1000    then sudo reboot; works without a network
    sudo netmod disable e1000

`hardware` exits with 1 if a device has no driver. From a machine in QEMU that got a
sound card after the installation:

    PCI
      00:01.0  1234:1111  QEMU's VGA (Bochs)               bochsvga
      00:02.0  8086:100E  Intel 82540EM Ethernet           e1000
      00:03.0  8086:2668  HD Audio                         not installed: driver-hdaudio
      00:1F.2  8086:2922  SATA (AHCI)                      ata
      00:1F.3  8086:2930  SMBus controller                 no driver
      2 bridges and the like, which need no driver (-a shows them)

    QOS has drivers for devices here that aren't installed:
      sudo pkg install driver-hdaudio   (then sudo reboot)

## How it works

### The table in a module's file

A driver states what it drives in a table (`qos/abi/hardware.h`, `QOS_HARDWARE`):
PCI devices or a PCI class, a USB device, processors, or something no bus lists
(COM1, IDE disks at their old ports). **The driver matches with that same table**, so
there is one source. It is in an ELF section of its own (`.qos.hardware.1`; the number
goes up when a line's layout changes), so programs read it from `mods/` without
loading the module. The signature covers it.

| Module | Its lines |
|---|---|
| `e1000`, `r8169`, `rtl8139`, `bce` | PCI devices; `bce` knows the BCM5709S and refuses it |
| `ata` | PCI classes AHCI and IDE, and the old ports |
| `nvme` | PCI class NVMe |
| `usb` | PCI classes xHCI and EHCI (for disks only) |
| `g19` | USB `046D:C229` |
| `hdaudio` | PCI class HD Audio |
| `radeon`, `bochsvga` | PCI devices |
| `thermal`, `perf` | processors |
| `serial` | COM1 |

The others have no table: no hardware of their own, always kept.

`Src/user/hardware/`: `module_file` reads a module's file, `matching` decides (both
pure: `tools/tests/run.sh hardware`), `this_machine` looks at the machine. The
installer uses the same files.

### The network drivers

`qos-system` has all of them (`NETWORK_DRIVERS` in `tools/build_lib.sh`) as `lib/net-NAME`,
with `lib/bce.fw`: about 200KB. QKernel loads only what is in `mods/`, so a disabled one takes no
memory. `netmod enable` has `sbin/update`'s daemon copy it into `mods/` (its signature is
checked), `disable` removes it there (clearance 3). An upgrade of `qos-system` also replaces the
enabled one in `mods/`, so that it fits the kernel. `netmod` is in the package `pkg`, which
`qos-system` needs: it is there before a driver can go.

### Packages and the installer

- `DRIVERS` in `tools/build_lib.sh` lists the drivers a machine may be without; packages are all of the above but
  `ata`, `serial` and the network drivers. `tools/pkg_stage_drivers.sh` stages them; `driver-g19` needs `driver-usb`.
- **`lib/drivers`** (`tools/driver_list.py`, made by the build, in `qos-system`) has every
  driver's table, so `hardware` can name the package of one that isn't installed.
- **The CD has all drivers**, as it doesn't know the machine. The installer removes the
  unneeded ones from the volume in memory before that is copied to the disk
  (`unneeded_modules`), with and without questions.
- Only what is certain goes: no line of the module fits anything in the machine. If something can't
  be looked up, or another module needs it, the module stays. `usb` goes by the
  controller, never by what is plugged in.

**To know:**

- A network card replaced by one with another driver: `sudo netmod enable NAME`.
- The packages `driver-e1000`, `-r8169`, `-rtl8139` and `-bce` (0.1.0) are from before
  `netmod` and aren't made any more.
- `pkg` has no record of the drivers the installer left on the disk, so `pkg upgrade`
  passes them over until their package is installed by name; one that replaced
  the CD's file can then be upgraded, not removed.

### Programs and modules without them

A missing import refuses a module or a program. So those that must run on every
machine don't import what may be missing:

- Drivers of cards tell others of themselves: `nvme` gives its disks to `ata` (`add_disk`), `radeon` and `bochsvga` add their card to
  `display` (`add_card`), `hdaudio` its HDMI output (`add_hdmi_sound`) and what the
  volume keys work on (`hotkeys::add_sound`). `startup` and `hotkeys` import none of them.
- Programs import weakly and ask first: `qos::runtime::has_module("perf")`
  (`qos/runtime/records.h`), the functions declared `[[gnu::weak]]`, and
  `qos_optional_modules` in the `CMakeLists.txt` (`cmake/OptionalModules.cmake`).
  So do `linux` (`perf`, `hdaudio`), `g19d` (`hdaudio`), `ftasklist` (`thermal`) and
  what looks for USB devices. `tools/pkg_publish.py` doesn't make such a module a need.
- A program that is about the module itself doesn't start without it: `audioctl`,
  `perfstat`, `temperature`.

## What it can't say

- **"No driver" is certain for this version only.** Drivers match on numbers, so an
  unlisted card isn't touched, even if it would work with a line added.
- **A module's name behind a device is no promise.** `r8169` only knows the chip after
  reading it, `perf` asks the processor, and `radeon` was only ever tried on a
  `9802`. What a driver said about its card is in the log (`sbin/dmesg`).
- **Behind a controller without a driver nothing is seen:** USB devices on an OHCI or
  UHCI port don't show. `hardware` says so at the controller.
- A machine that changes after the installation needs `hardware` run again.

## Checked

In QEMU: installed from the CD, both ways: only the drivers of that machine are on the disk. A
sound card and a USB controller added: `hardware` names their packages; from the mock,
`driver-hdaudio`, `driver-bce` and `driver-g19` (with `driver-usb`) installed, loaded after
the restart, `pkg verify` intact, removed again, files gone. Without the modules `linux`, `g19d` and
`update` run; `/dev/dsp` gives "No such device" and `perf_event_open` `ENOENT`. With them,
Linux programs play sound and count, and the volume keys work.

Not checked: on a real machine, so not `r8169`, `bce`, `radeon`, `g19` and `thermal` with
their hardware since they match with the table, nor sound over HDMI, whose way
from `startup` to `radeon` and `hdaudio` changed.

## Not built

- **Whether a driver runs or refused its card**, with the reason: `pci::claim(device,
  result)`, called by each driver.
- **QKernel deciding at each boot** by the tables, or loading a module when its device
  appears: both change QKernel, so they are the user's choice.
- **Names for devices no module knows:** vendors only (63 KB) or all of `pci.ids`
  (1.4 MB, as a package).
- `lspci`'s subsystem IDs, an `lsusb`, and ACPI: `lsacpi` prints a table's text, but device
  IDs in the `DSDT` are packed; no driver finds its device through ACPI.
