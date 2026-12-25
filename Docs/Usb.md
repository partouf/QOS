# USB: a native keyboard driver, and the Logitech G19's LCD

Part 1 covers what a native USB keyboard needs. Part 2 covers the G19's
320x240 LCD, which depends on most of part 1.

**Status:** the module `usb` (`Src/modules/usb/`, `Docs/Modules.md`) does
the xHCI part of part 1: the BIOS handoff, root ports, USB 2 hubs (with the
TT fields for low and full speed behind a high-speed hub), boot keyboards
into the keyboard topic through QKernel's `keyboard::key_changed`, a
software repeat, polled from the boot processor's timer tick
(`uptime::every_tick`). Tested in QEMU (`./run.sh --usb`, `USB_HUB=1`) and
on the E-350 (2026-12-09): the G19's hub (05e3:0607, high speed, root
port 4) and its keyboard (046d:c228, low speed, hub port 1, through the
hub's TT) enumerate, typing works. Not yet: hot-plug (port changes are only logged), USB 3
hubs, OHCI, MSI. The LCD: the module `g19` (2026-12-20, below and
`Docs/Modules.md`) makes it `/dev/fb1` and its keys
events (`g19.keys`), which `sbin/g19d` uses (`G19Daemon.md`).

**Special keys** (volume, play, ...): not in the boot keyboard's reports, so
from the HID interfaces next to it, at most three. Their reports have no fixed
layout: each interface's report descriptor says where the keys of the consumer
page are (`report_descriptor.cpp`, pure, host test `report_descriptor`), and
`special_keys.cpp` publishes what changed on `keyboard::SPECIAL_TOPIC`, for the
module `hotkeys` (`Modules.md`). An interface without such keys isn't listened
to. Works with the G19's interface 1 on the E-350 (volume, mute, play/pause,
next, previous; stop is `0xB7`). Its G-keys are on c229 (part 2), not here.

**Disks**: sticks and card readers, read only (`storage/storage.cpp`,
`storage/detail/transport.cpp`: the mass
storage class's bulk-only transport with SCSI commands; there is no command
that writes). Their files are at `/usb`, a card reader's (by what it calls
itself) at `/card`, a second one's at `/usb2` (`fs::add_disk`, `FsLayers.md`).
Cards come and go: whoever uses the place has the device asked, at most once a
second, so nothing runs for it, and a card swapped in between is noticed by
the device's answer to the next command. `storage/` knows no controller,
only `BulkDevice` (`bulk.h`), which xHCI (`devices/`) and EHCI have.

**EHCI** (`ehci.cpp`, `ehci_device.cpp`): the E-350's card reader, a Realtek
`0bda:0138`, is on the chipset's `00:13.2`, port 2. Only what that needs: control
and bulk transfers, with nobody told when they are done (looked at), devices of
high speed on the controller's own ports. No interrupt endpoints, so no
keyboards, and no hubs; slower devices are left to the companion controllers.
Each controller is taken from the BIOS, except one without companion controllers
(Intel's chipsets from the 6 series on): its own hub has the keyboard, so it is
left to the BIOS, which keeps that keyboard working as a PS/2 one.

On the xHCI side the events are now taken in by whoever waits, on any
processor, as well as by the timer tick: each waiter keeps its own
(`Controller::Waiter`).

Tested in QEMU (`qemu-xhci`, `usb-ehci`, `ich9-usb-ehci1` with `usb-storage`: 30MB
read back the same, three readers at once, taken out while reading, FAT16,
FAT32, no volume), and on the E-350 with a camera's card of 16GB: 32MB in 4.1 s
with `hashsum`, 1.2 s of it CPU time, so some 8MB/s; the card
taken out and put back. Not yet: writing, disks
plugged in after the boot (cards are fine), sectors of 4096 bytes, USB 3's faster
protocol (UAS), exFAT.

## How the keyboard worked before the module `usb`

QKernel's `qos::keyboard` (`Src/cpp/kernel/devices/keyboard.cpp`, `Docs/Kernel.md`)
reads PS/2 set 1 codes from port `0x60` on IRQ 1. On the E-350 the keyboard is
a USB keyboard, and that worked only because the BIOS emulates an 8042: its
USB driver runs in SMM, owns the controllers and traps ports `0x60`/`0x64`
(and raises IRQ 1). Limits:

- It depends on the firmware. A UEFI-only machine without CSM, or a BIOS
  without "USB legacy support", gives no keyboard.
- It only does the boot keyboard. Extra keys (media keys, the G19's G-keys,
  M-keys, LCD keys) and every other USB device are out of reach.
- It costs SMIs: every key, and the BIOS's own polling, stops the processor
  in SMM.
- The emulation stops for a controller once an OS takes that controller
  (the "handoff" below), so a native driver for a controller replaces the
  emulation on that controller. It can't run next to it.

The logical key codes already are the USB HID usages (keyboard page 7), so
a USB driver produces the same codes the PS/2 path does. The seam is
`detail::key_changed(logical, released, raw)`. It keeps the held keys,
publishes `KEY_DOWN`/`KEY_UP`/`CHAR` with the modifiers and the tick, and
handles the terminal key.

## The E-350's USB (`references/e350/lspci-vvv.txt`, `dmesg.txt`)

| PCI | Controller | Notes |
|---|---|---|
| 00:12.0, 00:13.0, 00:16.0 | SB800 OHCI (1002:4397) | full/low-speed companions of the EHCIs |
| 00:12.2, 00:13.2, 00:16.2 | SB800 EHCI (1002:4396) | high-speed; Linux applies the "AMD dummy qh" workaround |
| 00:14.5 | SB800 OHCI2 (1002:4399) | |
| 04:00.0 | ASMedia ASM1042 xHCI (1b21:1042) | USB 3, on a PCIe port (bus 4) |

In the Linux dmesg (an Ubuntu live boot), the G19 is on the **ASMedia
xHCI**:

```
usb 8-2:   05e3:0607 "USB2.0 Hub" (Genesys, high-speed): the G19's own hub
usb 8-2.1: 046d:c228 "G19 Gaming Keyboard", LOW-speed
           interface 0: HID keyboard (boot)    interface 1: HID device (extra keys)
```

That gives a native driver for this machine three hard parts: xHCI, a hub
(the keyboard isn't on a root port), and a low-speed device behind a
high-speed hub, which goes through the hub's transaction translator. In
xHCI the controller does that: the driver only fills in the TT hub's slot
and port in the device's slot context. The LCD (046d:c229) isn't in this
dmesg at all; see part 2.

Under QOS too, the G19 is plugged into the front panel's USB 3 port, which is
the ASM1042's. So the BIOS's 8042 emulation that QOS used before the module
`usb` covered this add-on xHCI, not only the SB800's controllers, and handing
the ASM1042 over to QOS ends the emulated keyboard. The SB800's OHCIs would
keep theirs. Read through `probed` (2026-12-09, scripts in
`Output/ports/usb/`):

| What | Value |
|---|---|
| Version | xHCI **0.96** (CAPLENGTH 32) |
| HCSPARAMS1 | 32 slots, 8 interrupters, **4 ports**: 1-2 USB 3, 3-4 USB 2 (supported-protocol capabilities at 0x810 and 0x820) |
| HCSPARAMS2 | **no scratchpad buffers**, ERST up to 2^15 entries, IST 1 |
| HCCPARAMS1 | **AC64 0** (32-bit addresses only: QOS's are anyway), **CSZ 0** (32-byte contexts), no port power control |
| Offsets | doorbells at BAR0 + 0x1800, runtime registers at + 0x1000, BAR0 `FE900000` (32-bit) |
| PCI capabilities | power management, **MSI** (64-bit), **MSI-X**, PCIe; legacy INTA on IRQ 11 |
| USBLEGSUP (0x800) | **BIOS owned 1**, OS owned 0; USBLEGCTLSTS `C0002001`: USB SMI enabled, SMI on OS ownership change enabled |
| State | running (USBCMD R/S, INTE), the BIOS's DCBAA at `A7AAC000` and event ring at `A7AAE400` (in "Reserved" memory), interrupter 0 on with IMOD 0xFA0 (1 ms) |
| Port 4 (USB 2) | **the G19's hub**: connected, enabled, high speed (PORTSC `00000E03`). Ports 1-3 empty |

The BIOS's event ring shows it working with two slots, 1 (the hub) and 2
(the keyboard): command completions, many control transfers on both
(it polls the hub through its control endpoint), and a Stopped event on
slot 2's interrupt IN endpoint (DCI 3). The newest events are a
re-enumeration (port status changes on port 4, Address/Configure
commands, one Context State Error). Odd: every DCBAA entry reads 0 at
the same time, as if the slots had been taken down. What the BIOS does
after a reset is not needed for a driver of our own, which starts with
its own DCBAA after the handoff.

## The layers a native keyboard needs

1. **Host controller driver**: rings or lists in DMA memory, doorbells,
   port reset and enable, control and interrupt transfers (bulk for the
   LCD).
2. **BIOS handoff** for every controller taken (below).
3. **Enumeration**: reset the port, then `GET_DESCRIPTOR(device)` (8
   bytes first for `bMaxPacketSize0` on full/low speed), `SET_ADDRESS`
   (xHCI: the Address Device command), the configuration descriptor with
   its interfaces and endpoints, `SET_CONFIGURATION`.
4. **Hub driver** (class 9): needed for the G19, since the keyboard sits
   behind its internal hub. It handles the hub descriptor, port power, port
   status by `GET_STATUS` or the hub's interrupt endpoint, reset of a
   downstream port, and its speed. In xHCI, a hub's slot also needs to be
   marked as a hub (Configure Endpoint with the Hub bit, number of ports,
   TT think time).
5. **HID boot keyboard**: `SET_PROTOCOL(boot)` and `SET_IDLE(0)` on the
   keyboard interface, then an interrupt IN endpoint of 8-byte reports
   (modifier bits, a reserved byte, up to 6 usages; `01` in every slot is
   "rollover", ignore the report). Comparing each report with the previous
   one gives the downs and ups. Modifier bit *n* is usage `0xE0 + n`. No
   report descriptor parsing is needed in boot protocol.
6. **Into the keyboard topic**: a QKernel export (`MODULES_ONLY`), built:
   `keyboard::key_changed(logical, released)`, around the existing
   `detail::key_changed`, so the characters, modifiers and terminal key stay
   in one place. **Repeat**: USB keyboards don't repeat (the host does), so
   `REPEAT` needs a software typematic: a timer that re-publishes the last
   held key after ~500 ms, then every ~33 ms. PS/2 gets this from the
   keyboard.

### Which host controller first

| | xHCI | OHCI | EHCI |
|---|---|---|---|
| Where | the E-350's ASM1042 (where the G19 is), every machine since ~2012 (this PC: Intel 8086:a2af, xHCI only) | the SB800's full/low-speed ports | the SB800's high-speed ports |
| Speeds | all, with the TT behind high-speed hubs done by the controller | full and low only | high only: a low-speed keyboard on a root port goes to the companion OHCI; behind a hub it needs split transactions in the driver |
| Model | rings of 16-byte TRBs (command ring, one event ring, a transfer ring per endpoint), device contexts in the DCBAA, doorbells | linked lists of endpoint and transfer descriptors (ED/TD), the HCCA with the interrupt tree, a frame counter | queue heads and qTDs (async list), a periodic frame list |
| Size (rough) | the largest: about 1500-2500 lines with hub support | about 800-1200 | similar to OHCI, plus companion routing |
| QEMU | `-device qemu-xhci` (also `nec-usb-xhci`) | `-device pci-ohci` | `-device usb-ehci` / `ich9-usb-ehci1` |
| Gotchas | scratchpad buffers (HCSPARAMS2), context size 32 or 64 bytes (HCCPARAMS1.CSZ), ring cycle bits and link TRBs, a TRB may not cross a 64KB boundary, port reset differs for USB2 and USB3 ports | the BIOS owns it through SMM (`HcControl.IR`, ownership change request in `HcCommandStatus`) | `CONFIGFLAG`: until it is set every port belongs to the companions |

Options:

- **xHCI only**: reaches the G19 where it is now and every modern machine.
  The largest piece, and it needs the hub driver at once for the G19 (a
  plain keyboard on a root port first, in QEMU and on this PC by
  passthrough).
- **OHCI only**: the smallest. On the E-350 the G19 would have to move
  from the front USB 3 port (the ASM1042) to one of the SB800's USB 2
  ports, and since EHCI isn't touched (`CONFIGFLAG` 0), all chipset
  ports go to the OHCIs. It still needs a hub driver for the G19, and
  newer machines have no OHCI.
- **Both, behind one interface** (a `usb` module with a controller
  abstraction, `ohci.cpp`/`xhci.cpp`): what a general stack becomes
  anyway. More work before the first key arrives.

Built: xHCI (`controller.cpp`), and EHCI for disks (`ehci.cpp`); no OHCI.

### BIOS handoff

- xHCI: extended capability ID 1 (USB Legacy Support). Set "OS Owned"
  (bit 24), wait for "BIOS Owned" (bit 16) to clear (Linux allows 1 s),
  then clear the SMI enables in USBLEGCTLSTS.
- EHCI: the same semaphore at `EECP` in PCI configuration space.
- OHCI: `HcControl.IR` set means SMM owns it. Set `OwnershipChangeRequest`
  and wait for `IR` to clear. In the E-350's dmesg, Linux's
  `quirk_usb_early_handoff` took **751 ms** on 00:12.0 and ~21 ms on the
  other OHCIs, so the wait has to be generous.
- After the handoff the 8042 emulation is gone for that controller. On a
  machine with a real PS/2 port, the PS/2 path keeps working. On the
  E-350, a driver that fails after the handoff leaves it without a
  keyboard (but `probed` still reaches it).

### Driving it: polling or interrupts

When this was chosen no module got interrupts. Since then `e1000` and `r8169`
take MSI (`interrupts::attach`, `pci::enable_msi`); `usb`, `ata` and `rtl8139`
still poll. The
controller polls the keyboard itself (interrupt endpoints every
`bInterval`, ~8-10 ms); the driver only has to look at the event ring or
TD done queue now and then. Options:

- **Polled from the BSP's timer tick**: chosen, `uptime::every_tick`: a module
  registers a function called at 100 Hz (interrupts off, so short). Key
  latency up to 10 ms, no MSI work. It also gives the software repeat its
  clock.
- **Polled by a program or loop on an AP**, like `netstack`'s `step()`:
  no kernel change, but it spends an AP or a share of one, and nothing
  else gets keys while that program isn't running.
- **MSI to a module's handler**: the ASM1042 and the SB800 controllers
  support MSI. QKernel hands out a vector and calls a registered module
  function (its module `interrupts`, built since for the network cards;
  `usb` doesn't use it). The best latency; handlers run in module code with
  interrupts off.

### Memory

`memory::allocate_dma` (contiguous, zeroed, whole pages) and
`memory::physical` cover everything. xHCI wants the DCBAA 64-byte aligned,
rings 64-byte aligned, contexts 64-byte aligned, and scratchpad pages of
the controller's page size. DMA memory is always below 4GB, so the
64-bit pointer fields just get a zero high half.

### Testing

- QEMU: `-device qemu-xhci -device usb-kbd` (full speed, root port), `-device
  usb-hub,bus=...` with `usb-kbd` behind it (the hub path), and `-device
  pci-ohci -device usb-kbd,bus=...` for OHCI. `./run.sh --usb` has the first,
  with `USB_HUB=1` the second. `-trace usb_xhci*` shows what the controller
  sees.
- Real devices on this PC: QEMU's `usb-host` (passthrough, needs access to
  `/dev/bus/usb`), for example the SteelSeries Apex 5 (1038:161c) here, or
  the G19 if it is brought over.
- The E-350 through `probed`: a test module put on the data partition,
  then the controller's registers read back. The keyboard can be lost
  after the handoff, but the network keeps the machine reachable.

## Part 2: the Logitech G19's LCD

### The device

Facts from two independent open-source drivers, `lg4l` (Linux kernel
`hid-g19.c`/`hid-gfb.c`) and `libg19` (libusb). Both are GPL, so they are
used here for the protocol facts only.

- The LCD is a **separate USB device, 046d:c229**, behind the G19's
  internal hub, next to the keyboard (c228). Besides the LCD it carries the
  G-keys, M-keys, M-key LEDs, the key backlight colour and the LCD's own
  keys, so all of the G19's "extras" need this device.
- **Power:** the LCD needs the G19's external power adapter. Without it
  the LCD stays dark, and c229 doesn't enumerate: in the E-350's dmesg
  (front USB 3 port, no adapter) only the G19's hub (4 ports) and c228 are
  there. The keyboard itself lights up on the front USB 3 port (up to
  900 mA) but not on a USB 2 port (500 mA). So for the LCD: the adapter, and
  for the lit keyboard without it, the front port.
  With the adapter (found 2026-12-20) the LCD lights up and c229
  enumerates on the hub's port 2, next to c228 on port 1. QOS sees it only
  at the boot: `usb` has no hot-plug, so after plugging the adapter in,
  restart.

| What | How |
|---|---|
| Frame | one **bulk OUT on endpoint 0x02** of 154112 bytes: a 512-byte header, then 320x240 RGB565 (153600 bytes) |
| Header | bytes 0-15 `10 0F 00 58 02 00 00 00 00 00 00 3F 01 EF 00 0F`, then byte *i* = *i* mod 256 for *i* = 16..511 |
| Pixel order | **column-major** (the panel is portrait inside): pixel *p* is x = *p* / 240, y = *p* % 240. Little-endian 16-bit words |
| LCD brightness | control OUT, bmRequestType `0x41` (vendor, interface), bRequest `0x0A`, wValue 0, wIndex 0. lg4l sends 9 bytes `[level 0-100, E2 12 00 8C 11 00 10 00]`. libg19 sends one byte (and has a bug that leaves it uninitialised). Take lg4l's |
| Key backlight colour | HID SET_REPORT (`0x21`, `0x09`), wValue `0x0307` (feature report 7), wIndex 1, data R, G, B (libg19 puts `FF` before them; unresolved) |
| M-key LEDs | SET_REPORT feature report 5 (wValue `0x0305`, wIndex 1): bits M1 `0x80`, M2 `0x40`, M3 `0x20`, MR `0x10` (libg19 puts `10` before them) |
| LCD keys | interrupt IN **0x81**, 2 bytes; byte 0 bits: 0 home/settings, 1 cancel/back, 2 menu, 3 OK, 4 right, 5 left, 6 down, 7 up |
| G/M keys | interrupt IN **0x83**, input report 2: byte 1 = G1-G8, byte 2 bits 0-3 = G9-G12, bits 4-7 = M1, M2, M3, MR (lg4l masks bit 6 of byte 3, "always on") |
| Init | lg4l: feature report 4 `02 00 00 00`, GET_REPORT 6, report 4 `02 80 00 FF`, then defaults. libg19: none, just claims every interface. c229 doesn't need it: `g19` sends none and frames show |

### Its descriptors (on the E-350, 2026-12-20)

c229 is a **high-speed** device (480 Mbit/s), on the E-350 at the ASMedia
xHCI's root port 4, G19 hub port 2 (route `0x00000002`). Its configuration
descriptor, 57 bytes, as `usb` logs it at the boot (the module logs the
configuration of every device none of its drivers takes, as "usb: ... slot
N: configuration +0: ..."):

```
09 02 39 00 02 01 04 C0 00 09 04 00 00 02 FF 00
00 05 07 05 81 03 02 00 07 07 05 02 02 00 02 01
09 04 01 00 01 03 00 00 06 09 21 11 01 21 01 22
61 00 07 05 83 03 07 00 07
```

| Descriptor | Fields |
|---|---|
| Configuration | 57 bytes in all, 2 interfaces, value 1, string 4, attributes `0xC0` (self-powered: the adapter), MaxPower 0 |
| Interface 0 | alternate 0, 2 endpoints, class `0xFF` (vendor), subclass 0, protocol 0, string 5: **the LCD** |
| Endpoint `0x81` | interrupt IN, 512 bytes, interval 7 (2^6 microframes: 8 ms): the LCD keys |
| Endpoint `0x02` | bulk OUT, 512 bytes: the frames |
| Interface 1 | alternate 0, 1 endpoint, class 3 (HID), subclass 0 (no boot protocol), protocol 0, string 6: **G-keys, M-keys, backlight** |
| HID | HID 1.11, country 33 (US), one report descriptor of 97 bytes (`0x61`) |
| Endpoint `0x83` | interrupt IN, 7 bytes, interval 7 (8 ms): the G/M keys |

This agrees with the table above: frames on bulk `0x02`, the LCD keys on
`0x81` and brightness on interface 0 (wIndex 0), the G/M keys on `0x83`
and the feature reports on interface 1 (wIndex 1). Interface 1 has no boot
protocol, so its key reports follow its report descriptor (97 bytes, not
read; the layout was found by pressing the keys, `G19Daemon.md`).

A frame is 154 KB. At high speed the bus is no longer the limit (a few ms
of bulk per frame at a realistic 30-40 MB/s); a frame written to `/dev/fb1`
takes about 10 ms, and a film played at 25 frames a second.

### What QOS needs for it

Everything from part 1 except HID boot reports: a host controller with
**bulk OUT** transfers (in xHCI one TD of ~3 TRBs, each ≤64KB and not
crossing a 64KB boundary; the frame buffer from `allocate_dma`, 38 pages),
the hub driver, enumeration, control transfers, and interrupt IN for the
keys. So the LCD comes after (or together with) the USB keyboard stack, not
before. With the stack there, the G19 part is small: one device to
recognise, a 512-byte header, a transpose, one bulk transfer, three
control requests.

### Decided (2026-12-20)

- **A module provides a framebuffer device** (`/dev/fb1`), the way
  `display` provides `/dev/fb0`: no daemon. The pixel work (the
  conversion, the transpose to column-major) is done on the writing
  program's core, as `display::show` does for `fb0`; the module then queues
  the frame as one bulk transfer, and the xHCI moves it by DMA. No loop on
  the boot processor beyond what `usb` already polls.
- **No ownership rules:** whoever writes gets the panel. Two programs
  writing at once give a mixed picture, and that is accepted.
- Built: a module of its own, `g19`, on new `usb` exports for modules
  (`claim`, `control_out`, `bulk_out`), offering RGB565 (`Docs/Modules.md`).
- `bin/linux` knows `fb1` too (its ioctls, mapping): ffmpeg plays on it,
  `ffmpeg -re -i FILE -s 320x240 -pix_fmt rgb565le -f fbdev /dev/fb1`, at
  25 frames a second on the E-350.
- The keys: events on `g19.keys` (`usb::listen`, the layout in `G19Daemon.md`); `sbin/g19d` uses them (`G19Daemon.md`).

### Options for how programs use it

As weighed before the decision above. Built: the module `g19` with `/dev/fb1`,
`g19::brightness` and the topic `g19.keys`; no `show`, `key_colour`, `m_leds` or
`/dev/g19`. The text console is `sbin/g19d`'s text mode.

- **A module `g19`** on top of a `usb` module's exports (control, bulk,
  interrupt IN on a given device). Exports like `g19::show(pixels)` (320x240
  RGB565, row-major; the module transposes), `g19::brightness(level)`,
  `g19::key_colour(r, g, b)`, `g19::m_leds(bits)`. Keys as events on a
  topic `g19` (LCD keys, G-keys, M-keys; `KEY_DOWN`/`KEY_UP` with a G19
  key number), so programs subscribe as they do to `keyboard`.
- **Inside the `usb` module**, as a device driver next to the HID keyboard:
  fewer exports between modules, but the USB module grows device-specific
  code.
- **What to show**, independent of the above:
  - a **text console**: 40x15 characters with an 8x16 font (the VGA
    font, CP437), for example a mirror of one of `channels`' terminals,
    or a status page (`thermal`'s temperature, uptime, network address,
    what each core runs; the E-350 has no screen attached when it runs
    headless);
  - **raw pixels** for programs (`show`), with a small drawing library in
    the runtime;
  - a **file**, `/dev/g19` through the file layers (`Docs/FsLayers.md`):
    write 153600 bytes, a frame appears.

## Open questions

- How many frames a second the panel takes at most (25 work).
