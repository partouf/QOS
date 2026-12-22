#!/usr/bin/env python3
"""Makes lib/bce.fw, the firmware the module bce loads into a BCM5709 or
BCM5716 (Docs/Bce.md), from third_party/bce/if_bcefw.h: the "b09" images
of the chip's five processors (RXP, TXP, TPAT, COM, CP) and the two
programs of its RV2P engine for the 5709 family ("xi"), nothing else.

    python3 -I tools/bce_firmware.py third_party/bce/if_bcefw.h OUT.fw

The file (little-endian 32-bit words; Src/modules/bce/firmware_file.h
reads it):
    magic "BCFW", format 1, release (major << 16 | minor << 8 | fix),
    notice length in bytes, part count;
    the notice: the header's copyright and permission text, which must go
    with the firmware, padded with zeros to whole words;
    the parts, each: target, kind, address, length in bytes, then for
    kind CONTENTS the length's bytes (whole words).
Targets: 1 RXP, 2 TXP, 3 TPAT, 4 COM, 5 CP, 6 RV2P program 1, 7 RV2P
program 2. Kinds: 0 START (address: where the processor starts, length
0), 1 CONTENTS (address: where in the processor's view), 2 ZEROS (that
many zero bytes there, none stored). A processor's parts come in the
order they are to be written, its START last. The output is read back and
checked before it is written."""

import pathlib
import re
import struct
import sys

MAGIC = b"BCFW"
FORMAT = 1
PROCESSORS = {"RXP": 1, "TXP": 2, "TPAT": 3, "COM": 4, "CP": 5}
RV2P_PROGRAMS = {"bce_xi_rv2p_proc1": 6, "bce_xi_rv2p_proc2": 7}
START, CONTENTS, ZEROS = 0, 1, 2
# the sections of a processor's image, in the order they are written; those
# whose array holds only zeros are stored as ZEROS
SECTIONS = ["Text", "Data", "Sbss", "Bss", "Rodata"]
PROCESSOR_VIEW = 0x08000000	# where the images' addresses start


def fail(message):
    print(f"bce_firmware: {message}", file=sys.stderr)
    sys.exit(1)


def number(source, name):
    found = re.search(rf"\b{name}\s*=\s*(0x[0-9a-fA-F]+|\d+)\s*;", source)
    if found is None:
        fail(f"no {name}")
    return int(found.group(1), 0)


def words(source, name):
    found = re.search(rf"\b{name}\s*\[[^\]]*\]\s*=\s*\{{(.*?)\}}\s*;", source, re.DOTALL)
    if found is None:
        fail(f"no array {name}")
    return [int(word, 16) for word in re.findall(r"0x[0-9a-fA-F]+", found.group(1))]


def notice(source):
    """The first two comments: the licence and the firmware's own notice"""
    comments = re.findall(r"/\*.*?\*/", source, re.DOTALL)
    if len(comments) < 2 or "firmware" not in comments[1]:
        fail("no copyright notice for the firmware at the top")
    return (comments[0] + "\n\n" + comments[1] + "\n").encode()


def processor_parts(source, processor):
    target = PROCESSORS[processor]
    prefix = f"bce_{processor}_b09Fw"
    parts = []
    for section in SECTIONS:
        length = number(source, f"{prefix}{section}Len")
        if length == 0:
            continue
        if length % 4 != 0:
            fail(f"{prefix}{section}: length {length} is no whole number of words")
        address = number(source, f"{prefix}{section}Addr")
        if address < PROCESSOR_VIEW:
            fail(f"{prefix}{section}: address {address:#x} below the processor's view")
        content = words(source, f"{prefix}{section}")[: length // 4]
        if any(content):
            if len(content) != length // 4:
                fail(f"{prefix}{section}: {len(content)} words for {length} bytes")
            parts.append((target, CONTENTS, address, length, struct.pack(f"<{len(content)}I", *content)))
        else:
            parts.append((target, ZEROS, address, length, b""))
    parts.append((target, START, number(source, f"{prefix}StartAddr"), 0, b""))
    return parts


def rv2p_parts(source):
    parts = []
    for name, target in RV2P_PROGRAMS.items():
        program = words(source, name)
        if not program or len(program) % 2 != 0:
            fail(f"{name}: {len(program)} words, not whole instructions of two")
        parts.append((target, CONTENTS, 0, 4 * len(program), struct.pack(f"<{len(program)}I", *program)))
    return parts


def release(source):
    major = number(source, "bce_RXP_b09FwReleaseMajor")
    minor = number(source, "bce_RXP_b09FwReleaseMinor")
    fix = number(source, "bce_RXP_b09FwReleaseFix")
    for processor in PROCESSORS:
        if (number(source, f"bce_{processor}_b09FwReleaseMajor"), number(source, f"bce_{processor}_b09FwReleaseMinor"),
                number(source, f"bce_{processor}_b09FwReleaseFix")) != (major, minor, fix):
            fail(f"{processor}: another release than RXP's")
    return major << 16 | minor << 8 | fix


def encode(release_number, notice_text, parts):
    padded = notice_text + b"\0" * (-len(notice_text) % 4)
    out = MAGIC + struct.pack("<4I", FORMAT, release_number, len(notice_text), len(parts)) + padded
    for target, kind, address, length, content in parts:
        out += struct.pack("<4I", target, kind, address, length) + content
    return out


def check(data):
    """Read the file back as the module does; the parts' bytes per target"""
    if data[:4] != MAGIC:
        fail("check: no magic")
    format_number, _, notice_length, count = struct.unpack_from("<4I", data, 4)
    if format_number != FORMAT:
        fail("check: format")
    at = 20 + notice_length + (-notice_length % 4)
    sizes = {}
    starts = set()
    for _ in range(count):
        if at + 16 > len(data):
            fail("check: a part's header past the end")
        target, kind, _, length = struct.unpack_from("<4I", data, at)
        at += 16
        if kind == CONTENTS:
            at += length
        if at > len(data) or target not in range(1, 8) or kind not in (START, CONTENTS, ZEROS) or length % 4 != 0:
            fail("check: a bad part")
        if kind == START:
            starts.add(target)
        sizes[target] = sizes.get(target, 0) + length
    if at != len(data):
        fail("check: bytes after the last part")
    if starts != set(PROCESSORS.values()) or not {6, 7} <= sizes.keys():
        fail("check: a processor without a start, or an RV2P program missing")
    return sizes


def main():
    if len(sys.argv) != 3:
        fail("usage: bce_firmware.py if_bcefw.h OUT.fw")
    source = pathlib.Path(sys.argv[1]).read_text()
    parts = []
    for processor in PROCESSORS:
        parts += processor_parts(source, processor)
    parts += rv2p_parts(source)
    data = encode(release(source), notice(source), parts)
    sizes = check(data)
    pathlib.Path(sys.argv[2]).write_bytes(data)
    names = {value: key for key, value in PROCESSORS.items()} | {6: "RV2P1", 7: "RV2P2"}
    print(f"  {sys.argv[2]}: {len(data)} bytes, {len(parts)} parts: "
          + ", ".join(f"{names[target]} {size}" for target, size in sorted(sizes.items())))


main()
