#!/usr/bin/env python3
"""Mark every file in directories of a FAT16 or FAT32 image executable, the
way QOS does (Docs/Fat32.md, "Executable files"): the file keeps the name it
shows, as a long name, and gets an alias ("NAME~N") whose extension starts
with QX; its third character is the owning clearance: --group N gives the
digit N, without it ' ' (QOS's default on FAT, clearance 9).
INTENTIONALLY OFF-SPEC, as in QOS (fat_entries.h, EXECUTABLE_EXTENSION):
the alias isn't derived from the long name, but it is a valid 8.3 name and
the long name's parts carry its checksum, so fsck.fat and other systems
accept it. Files with the attribute SYSTEM (QOS: core files) are left
alone.
For the test images (tools/fat_test_files.sh, put_system), where mtools
copies the programs without that mark.

  tools/fat_mark_executable.py [--group N] IMAGE[@@OFFSET] DIRECTORY...

OFFSET is the volume's start in bytes (a partition), 0 without one. The
directories' entries are written again in order (deleted ones dropped); a
directory that needs more room grows by free clusters (not FAT16's root).
On FAT32 the FSInfo free count is set to unknown, as QOS does.
"""
import struct
import sys

SECTOR = 512
ATTR_LONG_NAME = 0x0F
ATTR_DIRECTORY = 0x10
ATTR_VOLUME_ID = 0x08
ATTR_SYSTEM = 0x04
EXECUTABLE_EXTENSION = b"QX"	# the extension's first two characters; the third is free
THIRD = b" "	# the clearance: a digit, or ' ' for the default (9)
ALLOWED_SYMBOLS = "!#$%&'()-@^_`{}~"


class Volume:
	def __init__(self, image, offset):
		self.image = image
		self.offset = offset
		boot = self.read(0, SECTOR)
		(self.bytes_per_sector, self.sectors_per_cluster, self.reserved, self.fat_count, self.root_entries,
			total16, _, fat_size16) = struct.unpack_from("<HBHBHHBH", boot, 11)
		assert self.bytes_per_sector == SECTOR, "only 512-byte sectors"
		total = total16 or struct.unpack_from("<I", boot, 32)[0]
		self.is_fat32 = fat_size16 == 0
		self.fat_size = struct.unpack_from("<I", boot, 36)[0] if self.is_fat32 else fat_size16
		self.root_cluster = struct.unpack_from("<I", boot, 44)[0] if self.is_fat32 else 0
		self.fs_info = struct.unpack_from("<H", boot, 48)[0] if self.is_fat32 else 0
		self.first_root_sector = self.reserved + self.fat_count * self.fat_size
		root_sectors = (self.root_entries * 32 + SECTOR - 1) // SECTOR
		self.first_data_sector = self.first_root_sector + root_sectors
		self.cluster_count = (total - self.first_data_sector) // self.sectors_per_cluster
		self.cluster_bytes = self.sectors_per_cluster * SECTOR
		self.entry_size = 4 if self.is_fat32 else 2
		self.end = 0x0FFFFFFF if self.is_fat32 else 0xFFFF

	def read(self, at, count):
		self.image.seek(self.offset + at)
		return self.image.read(count)

	def write(self, at, data):
		self.image.seek(self.offset + at)
		self.image.write(data)

	def fat_entry(self, cluster):
		data = self.read(self.reserved * SECTOR + cluster * self.entry_size, self.entry_size)
		value = struct.unpack("<I" if self.is_fat32 else "<H", data)[0]
		return value & 0x0FFFFFFF if self.is_fat32 else value

	def set_fat_entry(self, cluster, value):
		for copy in range(self.fat_count):
			at = (self.reserved + copy * self.fat_size) * SECTOR + cluster * self.entry_size
			if self.is_fat32:
				old = struct.unpack("<I", self.read(at, 4))[0]
				self.write(at, struct.pack("<I", (old & 0xF0000000) | value))
			else:
				self.write(at, struct.pack("<H", value))
		if self.is_fat32 and self.fs_info:
			self.write(self.fs_info * SECTOR + 488, struct.pack("<I", 0xFFFFFFFF))

	def chain(self, cluster):
		clusters = []
		while 2 <= cluster < 2 + self.cluster_count and len(clusters) <= self.cluster_count:
			clusters.append(cluster)
			cluster = self.fat_entry(cluster)
		return clusters

	def cluster_at(self, cluster):
		return (self.first_data_sector + (cluster - 2) * self.sectors_per_cluster) * SECTOR

	def free_cluster(self):
		for cluster in range(2, 2 + self.cluster_count):
			if self.fat_entry(cluster) == 0:
				return cluster
		raise SystemExit("fat_mark_executable: the volume is full")

	# A directory's slots (32 bytes each), and where they go back
	def read_directory(self, cluster):
		if cluster == 0 and not self.is_fat32:
			return self.read(self.first_root_sector * SECTOR, self.root_entries * 32), None
		clusters = self.chain(cluster or self.root_cluster)
		return b"".join(self.read(self.cluster_at(c), self.cluster_bytes) for c in clusters), clusters

	def write_directory(self, cluster, clusters, data):
		if clusters is None:
			if len(data) > self.root_entries * 32:
				raise SystemExit("fat_mark_executable: FAT16's root is too small for the long names")
			self.write(self.first_root_sector * SECTOR, data.ljust(self.root_entries * 32, b"\0"))
			return
		while len(clusters) * self.cluster_bytes < len(data):
			fresh = self.free_cluster()
			self.set_fat_entry(fresh, self.end)
			self.set_fat_entry(clusters[-1], fresh)
			clusters.append(fresh)
		data = data.ljust(len(clusters) * self.cluster_bytes, b"\0")
		for i, c in enumerate(clusters):
			self.write(self.cluster_at(c), data[i * self.cluster_bytes:(i + 1) * self.cluster_bytes])


def checksum(short):
	total = 0
	for byte in short:
		total = (((total & 1) << 7) + (total >> 1) + byte) & 0xFF
	return total


def shown_short_name(entry):
	base = entry[0:8].decode("latin-1").rstrip(" ")
	extension = entry[8:11].decode("latin-1").rstrip(" ")
	if entry[12] & 0x08:
		base = base.lower()
	if entry[12] & 0x10:
		extension = extension.lower()
	return base + ("." + extension if extension else "")


def long_name_of(parts, short):
	"""The long name of parts (as they lie: the last part first), if valid"""
	if not parts or any(p[13] != checksum(short[0:11]) for p in parts):
		return None
	text = b"".join(p[1:11] + p[14:26] + p[28:32] for p in reversed(parts)).decode("utf-16-le", "replace")
	return text.split("\0")[0]


# Groups of slots: the long name's parts (if any) and their entry
def groups(data):
	result = []
	parts = []
	for at in range(0, len(data), 32):
		slot = data[at:at + 32]
		if slot[0] == 0x00:
			break
		if slot[0] == 0xE5:
			parts = []
			continue
		if slot[11] & 0x3F == ATTR_LONG_NAME:
			parts.append(slot)
			continue
		result.append((parts, slot))
		parts = []
	return result


def alias_character(c):
	if "a" <= c <= "z":
		return c.upper()
	if "A" <= c <= "Z" or "0" <= c <= "9" or c in ALLOWED_SYMBOLS:
		return c
	return "_"


def make_alias(name, number, third=None):
	"""As fat::make_alias (fat_entries.cpp), executable: intentionally off-spec"""
	third = third or THIRD
	dot = name.rfind(".")
	base = name if dot <= 0 else name[:dot]
	tail = "~" + str(number)
	chars = [alias_character(c) for c in base if c not in " ."][:8 - len(tail)] or ["_"]
	return ("".join(chars) + tail).ljust(8).encode("latin-1") + EXECUTABLE_EXTENSION + third


def long_name_parts(name, short):
	count = (len(name) + 12) // 13
	units = [ord(c) for c in name] + [0x0000]
	units += [0xFFFF] * (count * 13 - len(units))
	parts = []
	for number in range(count, 0, -1):	# the last part first
		chunk = b"".join(struct.pack("<H", u) for u in units[(number - 1) * 13:number * 13])
		order = number | (0x40 if number == count else 0)
		parts.append(bytes([order]) + chunk[0:10] + bytes([ATTR_LONG_NAME, 0, checksum(short)]) + chunk[10:22]
			+ b"\0\0" + chunk[22:26])
	return parts


def find_directory(volume, path):
	cluster = 0
	for part in [p for p in path.split("/") if p]:
		data, _ = volume.read_directory(cluster)
		for parts, entry in groups(data):
			name = long_name_of(parts, entry) or shown_short_name(entry)
			if entry[11] & ATTR_DIRECTORY and name.lower() == part.lower():
				cluster = struct.unpack_from("<H", entry, 26)[0] | (struct.unpack_from("<H", entry, 20)[0] << 16 if volume.is_fat32 else 0)
				break
		else:
			raise SystemExit(f"fat_mark_executable: no directory {path}")
	return cluster


def mark(volume, path, third=None):
	cluster = find_directory(volume, path)
	data, clusters = volume.read_directory(cluster)
	old = groups(data)
	taken = {entry[0:11] for _, entry in old}
	slots = []
	marked = 0
	for parts, entry in old:
		if entry[11] & (ATTR_DIRECTORY | ATTR_VOLUME_ID | ATTR_SYSTEM) or entry[8:10] == EXECUTABLE_EXTENSION:
			slots += parts + [entry]
			continue
		name = long_name_of(parts, entry) or shown_short_name(entry)
		number = 1
		while make_alias(name, number, third) in taken:
			number += 1
		short = make_alias(name, number, third)
		taken.add(short)
		slots += long_name_parts(name, short) + [short + bytes([entry[11], 0]) + entry[13:32]]
		marked += 1
	volume.write_directory(cluster, clusters, b"".join(slots))
	return marked


def main():
	arguments = sys.argv[1:]
	third = None
	if arguments[:1] == ["--group"] and len(arguments) > 1:
		if not (len(arguments[1]) == 1 and arguments[1].isdigit()):
			raise SystemExit("fat_mark_executable: --group takes a digit, 0 to 9")
		third = arguments[1].encode()
		arguments = arguments[2:]
	if len(arguments) < 2:
		raise SystemExit(__doc__)
	target, _, offset = arguments[0].partition("@@")
	with open(target, "r+b") as image:
		volume = Volume(image, int(offset or 0))
		for path in arguments[1:]:
			print(f"fat_mark_executable: {path}: {mark(volume, path, third)} files marked executable")


if __name__ == "__main__":
	main()
