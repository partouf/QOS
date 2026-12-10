#!/usr/bin/env python3
"""The client of sbin/probed (a Lua state on a QOS machine, Docs/UserPrograms.md).

  tools/probe.py HOST[:PORT] -e 'return qos.inb(0x64)'     run Lua, print the answer
  tools/probe.py HOST[:PORT] FILE.lua                      run a file
  tools/probe.py HOST[:PORT] -                             run stdin
  tools/probe.py HOST[:PORT] --data FILE -e CODE           FILE's bytes as qos.data, then CODE
  tools/probe.py HOST[:PORT] --flash IMAGE --disk N --model TEXT
      write IMAGE onto disk N (whose model must contain TEXT), read it back,
      and restart the machine; the boot sector (sector 0) must already be
      the same, since ata never writes it. Refused, before anything is sent,
      unless the image's etc/network.conf gives the machine HOST's address
      (QOS has no DHCP: without it the machine comes back unreachable).
      For the E-350: qosfs IMAGE put Output/ports/network_e350.conf
      etc/network.conf on a copy of the image first.
  tools/probe.py HOST[:PORT] --data-partition DISK_IMAGE --disk N --model TEXT
      from a disk image of tools/make_data_disk.sh, only the FAT32 data
      partition (its second entry; the zero sectors at its end aren't sent:
      a new FAT's free clusters may hold anything) and then sector 0 with
      the partition table, last (qos.disk_write_boot, a stopgap until QOS is
      updated per partition: Docs/PartitionedDisk.md), so a failure before
      it leaves the old one; then restarts. QOS's own part is --flash's.
      The boot code in sector 0 must already be the disk's. Needs a QOS with
      probe::disk_write_boot running.

The port is 7070 unless given. Exit code 0 if the chunk ran, 1 if it failed,
2 if the connection did.
"""
import argparse
import os
import pathlib
import socket
import subprocess
import sys

DEFAULT_PORT = 7070
CHUNK_SECTORS = 64	# 32KB per disk_write

FLASH = r"""
local disk, expected_model = %d, %s
local image = qos.data
assert(image and #image %% 512 == 0, "qos.data isn't whole sectors")
-- ata::model by its prefix: its parameters' types (so its mangled name) differ between builds
local function export_named(prefix)
	for index, _ in ipairs(qos.modules()) do
		for _, export in ipairs(qos.exports(index - 1)) do
			if export.name:sub(1, #prefix) == prefix then
				return export.name
			end
		end
	end
	error("no export " .. prefix .. "...")
end
local _, model = qos.call(export_named("_ZN3ata5model"), disk, qos.out(64))
model = model:gsub("%%z.*", "")
assert(model:find(expected_model, 1, true), "disk " .. disk .. " is '" .. model .. "', not " .. expected_model)
-- ata never writes sector 0: its boot code (bytes 0-439) and 55 AA must be
-- the same already; the disk signature and the partition table (440-509)
-- are the disk's and stay
local sector_0 = qos.disk_read(disk, 0, 1)
assert(sector_0:sub(1, 440) == image:sub(1, 440) and sector_0:sub(511, 512) == image:sub(511, 512),
	"the boot code differs from the disk's (ata never writes sector 0): nothing written")
local sectors = #image // 512
local step = %d
for first = 1, sectors - 1, step do
	local count = math.min(step, sectors - first)
	assert(qos.disk_write(disk, first, image:sub(first * 512 + 1, (first + count) * 512)),
		"writing sector " .. first .. " failed")
end
assert(qos.disk_flush(disk), "flush failed")
for first = 1, sectors - 1, step do
	local count = math.min(step, sectors - first)
	assert(qos.disk_read(disk, first, count) == image:sub(first * 512 + 1, (first + count) * 512),
		"sector " .. first .. " reads back differently")
end
qos.data = nil
qos.restart_after_reply()
return string.format("%%d sectors written to disk %%d (%%s) and read back; restarting", sectors, disk, model)
"""


# qos.data: sector 0 of a disk image (boot code, signature, table), then
# its data partition's first sectors
DATA_PARTITION = r"""
local disk, expected_model, start, step = %d, %s, %d, %d
local data = qos.data
assert(data and #data %% 512 == 0 and #data > 512, "qos.data isn't sector 0 and whole sectors")
local sector_0, partition = data:sub(1, 512), data:sub(513)
assert(qos.disk_write_boot, "this QOS can't write sector 0: --flash a newer one first")
local function export_named(prefix)
	for index, _ in ipairs(qos.modules()) do
		for _, export in ipairs(qos.exports(index - 1)) do
			if export.name:sub(1, #prefix) == prefix then
				return export.name
			end
		end
	end
	error("no export " .. prefix .. "...")
end
local _, model = qos.call(export_named("_ZN3ata5model"), disk, qos.out(64))
model = model:gsub("%%z.*", "")
assert(model:find(expected_model, 1, true), "disk " .. disk .. " is '" .. model .. "', not " .. expected_model)
local old = qos.disk_read(disk, 0, 1)
assert(old:sub(1, 440) == sector_0:sub(1, 440) and old:sub(511, 512) == sector_0:sub(511, 512),
	"the boot code differs from the disk's: --flash QOS first; nothing written")
local sectors = #partition // 512
for first = 0, sectors - 1, step do
	local count = math.min(step, sectors - first)
	assert(qos.disk_write(disk, start + first, partition:sub(first * 512 + 1, (first + count) * 512)),
		"writing sector " .. (start + first) .. " failed")
end
assert(qos.disk_flush(disk), "flush failed")
for first = 0, sectors - 1, step do
	local count = math.min(step, sectors - first)
	assert(qos.disk_read(disk, start + first, count) == partition:sub(first * 512 + 1, (first + count) * 512),
		"sector " .. (start + first) .. " reads back differently")
end
assert(qos.disk_write_boot(disk, sector_0), "writing sector 0 failed")
assert(qos.disk_read(disk, 0, 1) == sector_0, "sector 0 reads back differently")
qos.data = nil
qos.restart_after_reply()
return string.format("%%d sectors of the data partition from %%d and sector 0 written to disk %%d (%%s), read back; restarting",
	sectors, start, disk, model)
"""


def data_partition_payload(disk_image):
	"""Sector 0 of disk_image and its second partition (MBR entry 2) without
	the zero sectors at its end, and where that partition starts"""
	with open(disk_image, "rb") as image:
		sector_0 = image.read(512)
		if sector_0[510:512] != b"\x55\xAA":
			raise ValueError(f"{disk_image}: sector 0 isn't a boot sector")
		entry = sector_0[446 + 16:446 + 32]
		start = int.from_bytes(entry[8:12], "little")
		count = int.from_bytes(entry[12:16], "little")
		if entry[4] == 0 or start == 0 or count == 0:
			raise ValueError(f"{disk_image}: no second partition in its table")
		image.seek(start * 512)
		partition = image.read(count * 512).rstrip(b"\0")
	return sector_0 + partition.ljust((len(partition) + 511) // 512 * 512, b"\0"), start


def lua_string(text):
	"""text as a Lua string literal"""
	return '"' + "".join(c if c.isalnum() or c in " ._-:/" else "\\%03d" % ord(c) for c in text) + '"'


def connect(target):
	host, _, port = target.partition(":")
	return socket.create_connection((host, int(port) if port else DEFAULT_PORT), timeout=120)


def receive_exactly(connection, size):
	data = bytearray()
	while len(data) < size:
		piece = connection.recv(min(65536, size - len(data)))
		if not piece:
			raise ConnectionError("the connection ended")
		data += piece
	return bytes(data)


def request(connection, kind, body):
	connection.sendall(f"{kind} {len(body)}\n".encode() + body)
	header = bytearray()
	while not header.endswith(b"\n"):
		piece = connection.recv(1)
		if not piece:
			raise ConnectionError("the connection ended")
		header += piece
	status, size = header.decode().split()
	return status == "OK", receive_exactly(connection, int(size))


def qosfs_path():
	return os.environ.get("QOSFS") or str(pathlib.Path(__file__).resolve().parent.parent / "Output/qosfs/qosfs")


def check_network_conf(image_path, target):
	"""Whether the image's etc/network.conf gives the machine the address it
	is reached at (HOST of the target), so it can be reached after the
	restart: None if so, else why not"""
	host = target.rsplit(":", 1)[0] if target.count(":") == 1 else target
	try:
		address = socket.gethostbyname(host)
	except OSError as error:
		return f"can't resolve {host}: {error}"
	try:
		result = subprocess.run([qosfs_path(), image_path, "cat", "etc/network.conf"],
			capture_output=True, text=True, check=False)
	except OSError as error:
		return f"can't read etc/network.conf from {image_path} (qosfs: {error}; QOSFS=path)"
	if result.returncode != 0:
		return f"can't read etc/network.conf from {image_path}: {result.stderr.strip()}"
	lines = [line.split() for line in result.stdout.splitlines() if line.strip() and not line.lstrip().startswith("#")]
	if any(len(fields) >= 3 and fields[2].split("/")[0] == address for fields in lines):
		return None
	found = "; ".join(" ".join(fields) for fields in lines) or "nothing"
	return (f"the image's etc/network.conf doesn't give the machine {address} (it says: {found}); "
		f"it would come back unreachable. Put its own settings into a copy of the image first, "
		f"for the E-350: qosfs IMAGE put Output/ports/network_e350.conf etc/network.conf")


def main():
	parser = argparse.ArgumentParser(description="The client of QOS's sbin/probed")
	parser.add_argument("target", help="HOST or HOST:PORT")
	parser.add_argument("file", nargs="?", help="a Lua file, or - for stdin")
	parser.add_argument("-e", dest="code", help="Lua code to run")
	parser.add_argument("--data", metavar="FILE", help="send FILE's bytes first, as qos.data")
	parser.add_argument("--flash", metavar="IMAGE", help="write IMAGE onto --disk and restart")
	parser.add_argument("--disk", type=int)
	parser.add_argument("--model", help="text the disk's model must contain")
	parser.add_argument("--data-partition", metavar="DISK_IMAGE",
		help="write DISK_IMAGE's data partition and then its sector 0 onto --disk, and restart")
	arguments = parser.parse_args()
	if arguments.flash:
		refusal = check_network_conf(arguments.flash, arguments.target)
		if refusal is not None:
			print(f"probe: not flashed: {refusal}", file=sys.stderr)
			return 2
	try:
		with connect(arguments.target) as connection:
			if arguments.flash:
				if arguments.disk is None or not arguments.model:
					parser.error("--flash needs --disk and --model")
				image = open(arguments.flash, "rb").read()
				ok, answer = request(connection, "DATA", image)
				if ok:
					code = FLASH % (arguments.disk, lua_string(arguments.model), CHUNK_SECTORS)
					ok, answer = request(connection, "LUA", code.encode())
			elif arguments.data_partition:
				if arguments.disk is None or not arguments.model:
					parser.error("--data-partition needs --disk and --model")
				payload, start = data_partition_payload(arguments.data_partition)
				ok, answer = request(connection, "DATA", payload)
				if ok:
					code = DATA_PARTITION % (arguments.disk, lua_string(arguments.model), start, CHUNK_SECTORS)
					ok, answer = request(connection, "LUA", code.encode())
			else:
				if arguments.code is not None:
					code = arguments.code
				elif arguments.file == "-":
					code = sys.stdin.read()
				elif arguments.file:
					code = open(arguments.file).read()
				else:
					parser.error("give -e CODE, a FILE or -")
				ok = True
				if arguments.data:
					ok, answer = request(connection, "DATA", open(arguments.data, "rb").read())
				if ok:
					ok, answer = request(connection, "LUA", code.encode())
	except (OSError, ConnectionError, ValueError) as error:
		print(f"probe: {error}", file=sys.stderr)
		return 2
	sys.stdout.write(answer.decode(errors="replace"))
	return 0 if ok else 1


if __name__ == "__main__":
	sys.exit(main())
