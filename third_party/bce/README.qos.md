# The BCM5709/5716 firmware in QOS

`if_bcefw.h`: the firmware of Broadcom's (QLogic's) NetXtreme II chips as
FreeBSD carries it (`sys/dev/bce/if_bcefw.h`), unchanged, with its
copyright notice and licence at the top (BSD-2-Clause; the firmware data
may be distributed in hexadecimal or equivalent form with that notice).
Only the "b09" images (BCM5709 and BCM5716, release 6.0.17) and the
`bce_xi_rv2p_proc1`/`proc2` programs are used: `tools/bce_firmware.py`
extracts them, with the notice, into `lib/bce.fw`, which the module `bce`
loads into the chip (`Docs/Bce.md`). Nothing else of FreeBSD's driver is
in QOS.

SHA-256 of `if_bcefw.h`:
`3cc7b35f0eb6975a88ce75faf78c03a3f5fc653f820bddc74be2911979eab833`.

No local patches.
