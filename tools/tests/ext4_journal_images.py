#!/usr/bin/env python3
"""Journals as Linux's tools write them, for ext4_changes.sh (replayed):

  ext4_journal_images.py write IMAGE none|2|3 start|around
      transactions into IMAGE's journal with debugfs (2, 3: with those
      checksums): many blocks, some written twice, one that begins with the
      journal's own magic number, some revoked, one written again after that,
      and a last transaction without its commit block. around: the log moved so
      that it runs over the journal's end (only without checksums)
  ext4_journal_images.py compare IMAGE OTHER
      the same everywhere but in the two superblocks
"""
import re
import subprocess
import sys

MAGIC = bytes.fromhex("c03b3998")
JOURNAL_INODE = 8


def debugfs(image, *commands, write=False):
    with open(image + ".commands", "w", encoding="ascii") as file:
        file.write("\n".join(commands) + "\n")
    arguments = ["debugfs"] + (["-w"] if write else []) + ["-f", image + ".commands", image]
    done = subprocess.run(arguments, capture_output=True, text=True, check=True)
    return done.stdout, done.stderr


def journal_block(image, number):
    """Where block number of the journal is"""
    out, _ = debugfs(image, "bmap <%d> %d" % (JOURNAL_INODE, number))
    return int(re.search(r"^(\d+)$", out, re.M).group(1))


def block_size_of(data):
    return 1024 << int.from_bytes(data[1024 + 0x18:1024 + 0x1C], "little")


def write(image, checksums, place):
    with open(image, "rb") as file:
        size = block_size_of(file.read(2048))
    blocks = 16 * 1024 * 1024 // size
    first = blocks - 1200 if size == 1024 else blocks - 600     # free ones, near the end
    commands = ["jo" if checksums == "none" else "jo -c -v " + checksums]

    def transaction(numbers, letter, options="", magic_at=None):
        name = "%s.%s" % (image, letter)
        with open(name, "wb") as file:
            for index in range(len(numbers)):
                block = bytes([ord(letter)]) * (size - 4) + index.to_bytes(4, "big")
                file.write(MAGIC + block[4:] if index == magic_at else block)
        commands.append("jw %s -b %s %s" % (options, ",".join(map(str, numbers)), name))

    many = list(range(first, first + 300))
    transaction(many, "a", magic_at=2)
    transaction(many[10:20], "b", magic_at=0)
    commands.append("jw -r " + ",".join(map(str, many[15:30])))
    transaction(many[17:19] + [first + 400], "c")
    transaction(many[:50], "d", options="-c")       # -c: no commit block
    commands.append("jc")
    _, errors = debugfs(image, *commands, write=True)
    if len(errors.strip().splitlines()) > 1:        # (its version)
        sys.exit("FAILED: debugfs: " + errors)
    if place == "around":
        move_around(image, size)


def move_around(image, size):
    start_at = journal_block(image, 0) * size
    with open(image, "r+b") as file:
        file.seek(start_at)
        superblock = bytearray(file.read(1024))
        length, first = (int.from_bytes(superblock[at:at + 4], "big") for at in (0x10, 0x14))
        assert int.from_bytes(superblock[0x1C:0x20], "big") == first
        assert journal_block(image, length - 1) * size == start_at + (length - 1) * size
        file.seek(start_at + first * size)
        log = file.read((length - first) * size)
        by = 100        # blocks of the log before the end
        file.seek(start_at + first * size)
        file.write(log[by * size:] + log[:by * size])
        superblock[0x1C:0x20] = (length - by).to_bytes(4, "big")
        file.seek(start_at)
        file.write(superblock)


def compare(image, other):
    data, expected = (open(name, "rb").read() for name in (image, other))
    size = block_size_of(data)
    superblocks = {1024 // size, journal_block(image, 0)}
    different = [at for at in range(len(data) // size)
                 if data[at * size:(at + 1) * size] != expected[at * size:(at + 1) * size] and at not in superblocks]
    written = sum(data[at * size + 8:at * size + 9] in (b"a", b"b", b"c") for at in range(len(data) // size - 1200, len(data) // size))
    if different or len(data) != len(expected):
        sys.exit("FAILED: %s: not as e2fsck replays it: blocks %s" % (image, different[:10]))
    if written < 280:
        sys.exit("FAILED: %s: only %d of the logged blocks there" % (image, written))
    print("%s: as e2fsck replays it, %d logged blocks there" % (image, written))


if sys.argv[1] == "write":
    write(*sys.argv[2:])
else:
    compare(*sys.argv[2:])
