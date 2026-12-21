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
      partition (its second entry) up to its last cluster in use, in pieces
      (those that are all zeros aren't sent), and then sector 0 with
      the partition table, last (qos.disk_write_boot, a stopgap until QOS is
      updated per partition: Docs/PartitionedDisk.md), so a failure before
      it leaves the old one; then restarts. QOS's own part is --flash's.
      The boot code in sector 0 must already be the disk's. Needs a QOS with
      probe::disk_write_boot running.

  tools/probe.py HOST[:PORT] --pull IMAGE --disk N --model TEXT --sectors N
      the first N sectors of disk N (QOS's part, sector 0 on) into the file
      IMAGE, after a flush: the machine's QOS as it is now, the files put
      there since its last flash included (tools/flash_parts.sh)
  tools/probe.py HOST[:PORT] --put FILE PATH
      FILE to the file PATH on the machine (data/film.avi), in pieces, so
      of any size; read back and compared. --executable: a program
      (Output/mine.prt data/bin/mine)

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

# Lua: disk and expected_model set before it; model gets the disk's
MODEL_CHECK = r"""-- ata::model by its prefix: its parameters' types (so its mangled name) differ between builds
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
"""

FLASH = r"""
local disk, expected_model = %d, %s
local image = qos.data
assert(image and #image %% 512 == 0, "qos.data isn't whole sectors")
""" + MODEL_CHECK + r"""-- ata never writes sector 0: its boot code (bytes 0-439) and 55 AA must be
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


# The data partition goes over in pieces, each a request of its own (a
# partition can be bigger than a request, or than the machine's memory).
# Before them: the disk, its size, its boot code (qos.data: the new sector 0)
DATA_PARTITION_CHECK = r"""
local disk, expected_model, last = %d, %s, %d
local sector_0 = qos.data
assert(sector_0 and #sector_0 == 512, "qos.data isn't sector 0")
assert(qos.disk_write_boot, "this QOS can't write sector 0: --flash a newer one first")
""" + MODEL_CHECK + r"""assert(qos.disk_read(disk, last, 1), "the partition's last sector, " .. last .. ", can't be read: past the disk's end?")
local old = qos.disk_read(disk, 0, 1)
assert(old:sub(1, 440) == sector_0:sub(1, 440) and old:sub(511, 512) == sector_0:sub(511, 512),
	"the boot code differs from the disk's: --flash QOS first; nothing written")
"""

# One piece, written and read back: qos.data, or (is_zeros) zero sectors
DATA_PARTITION_PIECE = r"""
local disk, start, sectors, step, is_zeros = %d, %d, %d, %d, %s
local zeros = is_zeros and string.rep("\0", step * 512)
local function piece(first, count)
	if is_zeros then
		return count == step and zeros or zeros:sub(1, count * 512)
	end
	return qos.data:sub(first * 512 + 1, (first + count) * 512)
end
assert(is_zeros or #qos.data == sectors * 512, "qos.data isn't the piece")
for first = 0, sectors - 1, step do
	local count = math.min(step, sectors - first)
	assert(qos.disk_write(disk, start + first, piece(first, count)), "writing sector " .. (start + first) .. " failed")
end
assert(qos.disk_flush(disk), "flush failed")
for first = 0, sectors - 1, step do
	local count = math.min(step, sectors - first)
	assert(qos.disk_read(disk, start + first, count) == piece(first, count),
		"sector " .. (start + first) .. " reads back differently")
end
qos.data = nil
"""

# The last: sector 0 (qos.data) with the partition table
DATA_PARTITION_BOOT = r"""
local disk, sector_0 = %d, qos.data
assert(qos.disk_write_boot(disk, sector_0), "writing sector 0 failed")
assert(qos.disk_read(disk, 0, 1) == sector_0, "sector 0 reads back differently")
qos.data = nil
qos.restart_after_reply()
"""

PIECE_SECTORS = 8 * 2048	# 8MB


def used_sectors(image, start):
	"""How many sectors of the FAT32 partition at sector start are in use:
	up to its last cluster that isn't free"""
	image.seek(start * 512)
	boot = image.read(512)
	if boot[510:512] != b"\x55\xAA" or boot[82:90] != b"FAT32   ":
		raise ValueError("the second partition isn't FAT32")
	sectors_per_cluster = boot[13]
	reserved = int.from_bytes(boot[14:16], "little")
	fat_sectors = int.from_bytes(boot[36:40], "little")
	first_data = reserved + boot[16] * fat_sectors
	image.seek((start + reserved) * 512)
	entries = (len(image.read(fat_sectors * 512).rstrip(b"\0")) + 3) // 4
	return first_data + (entries - 2) * sectors_per_cluster	# entry 2 is the first cluster


def write_data_partition(connection, disk_image, disk, model):
	"""DISK_IMAGE's second partition (MBR entry 2), as far as it is in use,
	onto disk, then its sector 0; (whether it worked, the answer)"""
	with open(disk_image, "rb") as image:
		sector_0 = image.read(512)
		if sector_0[510:512] != b"\x55\xAA":
			raise ValueError(f"{disk_image}: sector 0 isn't a boot sector")
		entry = sector_0[446 + 16:446 + 32]
		start = int.from_bytes(entry[8:12], "little")
		count = int.from_bytes(entry[12:16], "little")
		if entry[4] == 0 or start == 0 or count == 0:
			raise ValueError(f"{disk_image}: no second partition in its table")
		used = used_sectors(image, start)

		def run(data, code):
			if data is not None:
				ok, answer = request(connection, "DATA", data)
				if not ok:
					return ok, answer
			return request(connection, "LUA", code.encode())

		ok, answer = run(sector_0, DATA_PARTITION_CHECK % (disk, lua_string(model), start + count - 1))
		first = sent = 0
		while ok and first < used:
			sectors = min(PIECE_SECTORS, used - first)
			image.seek((start + first) * 512)
			data = image.read(sectors * 512)
			is_zeros = not data.strip(b"\0")
			ok, answer = run(None if is_zeros else data, DATA_PARTITION_PIECE
				% (disk, start + first, sectors, CHUNK_SECTORS, "true" if is_zeros else "false"))
			sent += 0 if is_zeros else sectors
			first += sectors
		if ok:
			ok, answer = run(sector_0, DATA_PARTITION_BOOT % disk)
	if not ok:
		return ok, answer
	return ok, (f"{used} sectors of the data partition ({count} sectors from {start}) and sector 0 written to disk "
		f"{disk}, read back ({sent} sent, the others zeros); restarting\n").encode()


# QOS's part of the disk as it is now, after a flush: a request a piece
PULL_CHECK = r"""
local disk, expected_model = %d, %s
""" + MODEL_CHECK + r"""
assert(qos.disk_flush(disk), "flush failed")
return model
"""
PULL_PIECE = r"""
local bytes = qos.disk_read(%d, %d, %d)
assert(bytes, "sectors can't be read")
return bytes
"""
PULL_SECTORS = 512	# 256KB a request


def pull_image(connection, path, disk, model, sectors):
	"""sectors 0 to sectors - 1 of the disk into the file path (an image as
	--flash takes it); (whether it worked, the answer)"""
	ok, answer = request(connection, "LUA", (PULL_CHECK % (disk, lua_string(model))).encode())
	if not ok:
		return ok, answer
	found = answer.decode(errors="replace").strip()
	with open(path, "wb") as file:
		for first in range(0, sectors, PULL_SECTORS):
			count = min(PULL_SECTORS, sectors - first)
			ok, answer = request(connection, "LUA", (PULL_PIECE % (disk, first, count)).encode())
			if not ok:
				return ok, answer
			if len(answer) != count * 512 + 1:	# an answer's result ends its line
				return False, f"sectors {first} to {first + count - 1}: {len(answer) - 1} bytes came\n".encode()
			file.write(answer[:-1])
	return True, f"{sectors} sectors of disk {disk} ({found}) in {path}\n".encode()


PUT_PIECE = r"""
local file = assert(io.open(%s, "%s"))
assert(file:write(qos.data))
assert(file:close())
qos.data = nil
"""

# A piece of the file as it is there; the host compares
PUT_READ = r"""
local file = assert(io.open(%s, "rb"))
assert(file:seek("set", %d))
local data = file:read(%d) or ""
file:close()
return data
"""


PUT_EXECUTABLE = r"""
for index, _ in ipairs(qos.modules()) do
	for _, entry in ipairs(qos.exports(index - 1)) do
		if entry.name:sub(1, 16) == "_ZN2fs9set_flags" then
			assert(qos.call(entry.name, %s, 1) & 0xFF == 1, "can't be marked executable")	-- fs::EXECUTABLE
			return
		end
	end
end
error("no fs::set_flags")
"""


def put_file(connection, source, path):
	"""source to the file path on the machine, read back and compared;
	(whether it worked, the answer)"""
	piece_size = PIECE_SECTORS * 512
	name = lua_string(path)
	with open(source, "rb") as file:
		mode = "wb"
		while (data := file.read(piece_size)) or mode == "wb":
			ok, answer = request(connection, "DATA", data)
			if ok:
				ok, answer = request(connection, "LUA", (PUT_PIECE % (name, mode)).encode())
			if not ok:
				return ok, answer
			mode = "ab"
		file.seek(0)
		at = 0
		while data := file.read(piece_size):
			ok, answer = request(connection, "LUA", (PUT_READ % (name, at, len(data))).encode())
			if not ok:
				return ok, answer
			if answer != data + b"\n":	# an answer's result ends its line
				return False, f"{path}: reads back differently in the piece at {at}\n".encode()
			at += len(data)
	return True, f"{path}: {at} bytes written, read back the same\n".encode()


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
	parser.add_argument("--pull", metavar="IMAGE", help="read --sectors of --disk into IMAGE")
	parser.add_argument("--sectors", type=int, help="with --pull: how many, from sector 0")
	parser.add_argument("--put", nargs=2, metavar=("FILE", "PATH"), help="copy FILE to PATH on the machine")
	parser.add_argument("--executable", action="store_true", help="with --put: PATH is a program")
	parser.add_argument("--end", type=int, metavar="NUMBER",
		help="end the program NUMBER (tasklist's NUM) and the programs started from it")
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
				ok, answer = write_data_partition(connection, arguments.data_partition, arguments.disk, arguments.model)
			elif arguments.pull:
				if arguments.disk is None or not arguments.model or not arguments.sectors:
					parser.error("--pull needs --disk, --model and --sectors")
				ok, answer = pull_image(connection, arguments.pull, arguments.disk, arguments.model, arguments.sectors)
			elif arguments.put:
				ok, answer = put_file(connection, *arguments.put)
				if ok and arguments.executable:
					marked, why = request(connection, "LUA", (PUT_EXECUTABLE % lua_string(arguments.put[1])).encode())
					ok, answer = marked, answer if marked else why
			elif arguments.end is not None:
				ok, answer = request(connection, "LUA",
					f"local done, why = qos.kill({arguments.end}) return done or error(why, 0)".encode())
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
