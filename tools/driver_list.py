#!/usr/bin/env python3
"""lib/drivers: what every driver drives, for the drivers a machine hasn't got
(bin/hardware names their package, Docs/HardwareSupport.md).

  tools/driver_list.py OUT MODULE.prt...

A record per line of a module's table (qos/abi/hardware.h): the module's name,
16 bytes filled up with zeros, then the line as it is in the section."""
import pathlib
import struct
import sys

SECTION, LINE_BYTES = b".qos.hardware.1", 64


def table_of(data):
	"""the section's bytes in a 64-bit ELF file"""
	offset, = struct.unpack_from("<Q", data, 40)
	size, count, names = struct.unpack_from("<HHH", data, 58)
	sections = [struct.unpack_from("<IIQQQQ", data, offset + i * size) for i in range(count)]
	texts = sections[names][4]
	for name, _, _, _, start, length in sections:
		if data[texts + name:data.index(b"\0", texts + name)] == SECTION:
			return data[start:start + length]
	return b""


out = b""
for path in map(pathlib.Path, sys.argv[2:]):
	table = table_of(path.read_bytes())
	if not table or len(table) % LINE_BYTES:
		sys.exit("driver_list: %s has no table of its hardware" % path)
	for at in range(0, len(table), LINE_BYTES):
		out += path.stem.encode().ljust(16, b"\0") + table[at:at + LINE_BYTES]
pathlib.Path(sys.argv[1]).write_bytes(out)
