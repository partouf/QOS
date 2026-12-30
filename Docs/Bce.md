# The module bce: Broadcom NetXtreme II BCM5709/BCM5716

`Src/modules/bce/` drives the Gigabit Ethernet chips of the NetXtreme II
5709 family ("b09"): the BCM5709 (PCI `14E4:1639`) and the BCM5716
(`14E4:163B`, the PowerEdge R210 II's two ports, `01:00.0` and `01:00.1`).
QEMU has no such chip: the driver is tested on hardware. Its facts
(registers, values, the order of the steps) come from FreeBSD's `bce(4)`;
none of its code is in QOS, only the chip's firmware
(`third_party/bce/if_bcefw.h`, unchanged, with its notice).

## The chip

Unlike an e1000, the 5709 is a small multiprocessor: five MIPS processors
(RXP receive, TXP send, TPAT, COM completion, CP command) and a microcoded
engine (RV2P) run firmware the driver loads at every start, and a sixth
processor runs the bootcode from the card's NVRAM (it gives the MAC
address, keeps the PHY and any management firmware going, and wants a
handshake around a reset). The driver talks to the chip through:

- **BAR0** (32 MB): registers; only the first 128 KB are mapped
  (`registers::MAPPED_BYTES`): everything the driver touches directly is
  below `0x11100` (the mailboxes of connections 0 and 16). The device
  window of QOS is 32 MB for all devices, so mapping the whole BAR is out.
- **The register window** (offsets `0x78` address, `0x80` data, in BAR0):
  the chip's internal space: the processors' registers and scratchpads
  (the firmware goes there word by word) and the bootcode's shared memory
  (found through a signature at `0x160000`).
- **Contexts**: per connection (receive is connection 0, send 16), kept in
  two host pages the chip is given at setup.
- **Chains of buffer descriptors** in host pages (receive: 4 pages, 1020
  buffers of 2 KB; send: 2 pages, 510 buffers): each page's last
  descriptor points at the next page. The driver says how far it filled a
  chain through a mailbox (a 16-bit producer and a byte count); the chip
  says how far it got in the **status block**, which it writes into host
  memory itself (the coalescing timers: within about 20 µs of a frame;
  the background work also asks for a write four times a second).
- **The PHY** at MDIO address 1, through the MAC's MDIO register.

## Bringing a port up

`cards.cpp` reads `lib/bce.fw` once, then for each port in PCI order:
BAR0 mapped, memory decoding and bus mastering on, INTx off, then
`Card::start`:

1. The register window on (PCI config `0x68`), chip id read (5709 family;
   revisions A and the early B steps refused), copper or SerDes (SerDes
   refused), shared memory found, bootcode version, management firmware.
2. Reset: DMA stopped, bootcode told (step 1), soft reset, the window on
   again, byte order checked (`0x01020304`), bootcode waited for (step 2),
   its VLAN capability acknowledged.
3. Setup: interrupts masked for now, DMA configuration, the context
   memory and its two host pages, the RV2P programs and the five
   processors' images loaded (all but the RXP started), the mailbox queue,
   4 KB pages for RV2P and the send BD reader.
4. MAC address from shared memory; status and statistics blocks, the
   coalescing timers, DMA on, the bootcode's last step (3), the RXP
   started, every block on.
5. Receive limit (1522 bytes), the filter (own address and broadcast;
   VLAN tags kept in the frame unless management firmware runs, then the
   driver puts them back), the receive chain filled and its context, the
   send chain's context.
6. The PHY: advertises 10/100/1000 half and full duplex (no pause), and
   autonegotiation restarts (no PHY reset).

Then the port is added to `netdev` as `bce N`. The background work
(every 250 ms on the boot processor) sends the bootcode its heartbeat,
reads the link from the PHY and, when it changes, sets the MAC's port
mode (MII, GMII) and duplex.

## Interrupts

Each port sends its interrupts as messages (MSI) to the boot processor
(QKernel's module `interrupts`), so that nothing has to look for frames
while there are none. Attached before the port starts, as the chip is set
up for them, and allowed once it runs:

- **One-shot:** the chip masks itself after each interrupt. The handler
  only notes the status block's index; `look_after`, right after it, arms
  the next with that index (`0x84`). If the chip wrote the status block
  again since, it interrupts at once, so no frame is overlooked.
- **A link change** goes on interrupting until its attention bit is
  acknowledged (`0x88` set, `0x8C` clear).
- **If they don't arrive** the port is polled again, as before there were
  interrupts: a mistake here must not cut off a rented server.
  At every look (250 ms) the chip is asked for an interrupt; if the
  status block moved on and none came, the next is armed again, and after
  4 such looks in a row the port says so and `is_polled()` is true until
  the next start (`interrupt_watch.cpp`, host test `bce_interrupts`).
  Until then frames are still read at every timer tick (10 ms).

Not tried on hardware yet: QEMU has no such chip.

## The firmware file

`tools/bce_firmware.py` (run by `./build.sh bce`) extracts the b09 images
from `third_party/bce/if_bcefw.h` (release 6.0.17) into
`Output/x86_64/bce.fw`: a header, the header file's copyright notice (it
must go with the firmware), then parts (processor, kind, address, length,
words); the tool's comment has the layout, `firmware_file.cpp` reads it
(host test `tools/tests/run.sh bce_firmware`). The RV2P programs need no
change for 4 KB pages (their page field already says 255 BDs a page).

## Getting it onto a machine

`bce` and its firmware are in every image and in the package `qos-system`
(since 2026-12-30). Without such a card the module does nothing and
doesn't read the firmware. An install or survey disk:
`tools/make_survey_disk.sh`. With
`NETWORK_CONF=file`, a line `bce 0 ADDRESS/PREFIX gateway GATEWAY`.

## Left out

SerDes ports (5709S, `163A`) and remote PHYs, the 5706/5708, revision A
chips, MSI-X, checksum and segmentation offloading, jumbo
frames, multicast (the hash stays empty), flow control, NVRAM access, the
statistics (the block is written, not read), Wake-on-LAN, stopping a port.

## What the screen shows

```
bce: lib/bce.fw read, release 6.0.17: RXP 38400 TXP 16392 TPAT 9712 COM 22296 CP 23500 RV2P 1 2296 RV2P 2 3720
bce 0: BCM5716 on PCI 01:00.0, registers at 0xC0000000 (32768 KB, 128 KB mapped)
bce 0: interrupts: messages (MSI)
bce 0: chip id 0x5709..., copper, shared memory at 0x..., bootcode X.Y.Z, no management firmware
bce 0: reset: done, the bootcode answered
bce 0: context memory: ready
bce 0: firmware: loaded, RXP program counter 0x08003210, TXP mode 0x...
bce 0: MAC D4:AE:52:CF:FB:82
bce 0: blocks started, status block at 0x...
bce 0: rings: 1020 receive and 510 send buffers, receiving
bce 0: PHY 0x..., autonegotiating (10/100/1000)
bce 0: running, added to netdev as bce and this number
bce at 0x..., 01 exports registered
bce 0: link up, 1000 Mb/s, full duplex          (a few seconds later)
bce 0: first frame received / first frame sent
```

A failing step says which and what it read, then `bce N: not started`.
Trouble later: `its interrupts don't arrive: polled from now on` (above),
`sending stuck: producer P, the chip's consumer C, status
block index I` (the chip doesn't take what is sent: a context, mailbox or
firmware problem), `the chip reports a block error, attention bits ...`
(a block or processor aborted).

## Where to look first if it fails

- The register window through BAR0 (Linux's bnx2 uses it so; FreeBSD goes
  through PCI configuration space): a wrong chip id or shared memory base.
- The bootcode handshake (`reset: the bootcode didn't ...`): its mailbox
  word shows how far it got.
- The context pages (5709 only): `context memory: ... not taken`.
- No `first frame received`: the receive context (type word, high-water
  mark, `MQ_MAP_L2_5`), the chain's first-page address, the mailbox order
  (filled before the context is written, as FreeBSD does), the filter.
- `sending stuck`: the send context (`0x80`, `0x240`, `0x258`/`0x25C` on
  the 5709), the mailbox offsets `0x88`/`0x90` of connection 16.
- Link up but nothing passes: the MAC's port mode (`link.cpp`), or
  management firmware sharing the port.
