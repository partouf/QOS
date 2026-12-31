#!/usr/bin/env python3
"""Make a QOS package from staged files and publish it on BinDist (Docs/Packages.md).

  python3 -I tools/pkg_publish.py NAME UPSTREAM_VERSION STAGED_DIR [--revision N]
      [--summary TEXT] [--release qos-1] [--arch x86_64] [--needs NEED...] [--packages DIR]
      [--command bin/X...] [--signing-key KEY] [--out DIR]
      [--api URL --admin-key KEY] [--product-prefix P] [--product-suffix S]

The package's version is semver MAJOR.MINOR.PATCH (BinDist orders by
it): UPSTREAM_VERSION (MAJOR.MINOR.PATCH, or MAJOR.MINOR) with the patch
number carrying QOS's revision, PATCH * 100 + N (upstream 1.3.1, the first
build 1.3.100, --revision 1 1.3.101). The manifest keeps "upstream" and
"revision" besides; release and arch are fields of the manifest, never
part of the version.

STAGED_DIR holds the package's files as they go into data/pkg/NAME/ on QOS
(bin/hello, lib/libgreet.so, share/...), and in system/ its system files as
they go from the root (system/bin/linux: bin/linux on the QOS volume, through
sbin/update; system/QKernel and system/mods/NAME, signed, used from the next
boot; system/data/linux/lib/libc.so.6: there on the data partition;
"system": true in the manifest). The tool makes into DIR (default
Output/packages/NAME-VERSION):

  NAME-VERSION.tar.gz  the files (ustar, sorted, owner 0, times 0)
  manifest.json        name, version, release, arch, summary, provides,
                       needs, commands, the archive's size and SHA-256,
                       every file with its size, SHA-256 and executable mark
  manifest.sig         QOS's signature of manifest.json (tools/qossign with
                       the development key unless --signing-key): the
                       block table and trailer qossign appends, without
                       the content

What a package provides and needs comes from its ELF files, as objects in
the manifest: each shared library's SONAME (else its file name) is provided
({"library": NAME, "version": the package's version}); each DT_NEEDED with
".so" that the package doesn't provide is needed ({"library": NAME}, with
"at_least" the newest version of the package in --packages, default
Output/packages, that provides it: what it was built against; a library
no package made there provides is the system's, without a version); each
DT_NEEDED without ".so" is a module ({"module": NAME}), and each undefined
symbol that module's import library (Output/x86_64/libNAME.so) defines is
needed ({"export": SYMBOL}). --needs adds more or replaces one, in text:
package:zlib>=1.3.100, so:libgreet.so>=1.2.0, module:perf.

The packager's optional STAGED_DIR/pkginfo.json (or --info FILE; not put
into the archive) adds what the files can't tell, into the manifest:

  {"summary": "one line (--summary wins)",
   "description": "what it is, any length",
   "category": "net",
   "needs": [{"package": "ca-certificates"}, {"library": "libz.so", "at_least": "1.3.100"}]}

Its needs are added to the derived ones, or replace one of the same kind
and name; --needs comes after them.
Commands: the executable files in bin/ unless --command names them.

With --api and --admin-key (or BINDIST_ADMIN_KEY; the hosted service's
keys are TENANT.SECRET) it uploads them through the management API: the
application PREFIX+NAME+SUFFIX (the product; the prefix and suffix only
when one account holds several archs; made if missing, tagged qos-pkg,
RELEASE and ARCH, visible to the customers named with --customer), the
version with the three files (archive MAIN, manifest and signature CONFIGURATION), then
enables the version (--keep-disabled: not). The hosted service takes one
file per version through its upload call, so by default the files go
through its large-file flow (--upload reserved: every file's upload URL
asked for before the version exists, then stored, then completed);
--upload multipart is the documented form (the mock takes both).
"""
import argparse
import gzip
import hashlib
import io
import json
import os
import pathlib
import re
import subprocess
import sys
import tarfile
import time
import urllib.error
import urllib.request
import uuid

ROOT = pathlib.Path(__file__).resolve().parent.parent
QOSSIGN = ROOT / "Output" / "qossign" / "qossign"
DEFAULT_KEY = pathlib.Path(os.environ.get("QOS_SIGNING_KEYS", pathlib.Path.home() / ".config/qos/signing")) / "development.key"
READELF = os.environ.get("READELF", "readelf")


def sha256_of(data):
	return hashlib.sha256(data).hexdigest()


def is_elf(path):
	with open(path, "rb") as file:
		return file.read(4) == b"\x7fELF"


def elf_type(path):
	"""'EXEC', 'DYN' or another, from the ELF header"""
	with open(path, "rb") as file:
		header = file.read(18)
	value = int.from_bytes(header[16:18], "little")
	return {2: "EXEC", 3: "DYN"}.get(value, "OTHER")


def is_linux_elf(path):
	"""Whether an ELF file is Linux's (run by bin/linux, its needs Linux's own): no QOS note
	(qos/abi/program_note.h), and Linux's loader as its interpreter or glibc among its needs"""
	notes = subprocess.run([READELF, "-nW", str(path)], capture_output=True, text=True).stdout
	if "QOS " in notes or "\n  QOS" in notes:
		return False
	program = subprocess.run([READELF, "-lW", str(path)], capture_output=True, text=True).stdout
	return "ld-linux" in program or "libc.so.6" in dynamic_of(path)[0]


def dynamic_of(path):
	"""(needed, soname) from the dynamic section"""
	output = subprocess.run([READELF, "-dW", str(path)], capture_output=True, text=True, check=True).stdout
	needed, soname = [], None
	for line in output.splitlines():
		if "(NEEDED)" in line:
			needed.append(line.split("[", 1)[1].rstrip("]"))
		elif "(SONAME)" in line:
			soname = line.split("[", 1)[1].rstrip("]")
	return needed, soname


def dynamic_symbols(path):
	"""(defined, undefined, weakly undefined) global and weak symbols of .dynsym"""
	output = subprocess.run([READELF, "--dyn-syms", "-W", str(path)], capture_output=True, text=True, check=True).stdout
	defined, undefined, weak = set(), set(), set()
	for line in output.splitlines():
		fields = line.split()
		if len(fields) < 8 or not fields[0].endswith(":") or fields[4] not in ("GLOBAL", "WEAK"):
			continue
		name = fields[7].split("@", 1)[0]
		if fields[6] == "UND":
			(undefined if fields[4] == "GLOBAL" else weak).add(name)
		else:
			defined.add(name)
	return defined, undefined, weak


def module_exports(imports_dir, module, cache={}):
	"""The exports of a module, from its import library libMODULE.so"""
	if module not in cache:
		library = pathlib.Path(imports_dir) / ("lib%s.so" % module)
		cache[module] = dynamic_symbols(library)[0] if library.exists() else None
	return cache[module]


KINDS = {"so": "library", "module": "module", "export": "export", "package": "package"}


def need_from_text(text):
	"""so:libz.so>=1.3.0, module:fs, package:zlib>=1.3.100 as a manifest entry"""
	kind, _, rest = text.partition(":")
	if kind not in KINDS or not rest:
		sys.exit("pkg_publish: %s: not so:, module:, export: or package:" % text)
	name, _, at_least = rest.partition(">=")
	entry = {KINDS[kind]: name}
	if at_least:
		if kind not in ("so", "package") or len(at_least.split(".")) != 3:
			sys.exit("pkg_publish: %s: >= only for so: and package:, with MAJOR.MINOR.PATCH" % text)
		entry["at_least"] = at_least
	return entry


def built_providers(packages_dir, own_name):
	"""library name -> (package, version) for the packages already made in
	packages_dir (Output/packages): the newest version that provides it.
	A package built against one of them needs at least that version."""
	providers = {}
	for manifest_path in pathlib.Path(packages_dir).glob("*/manifest.json"):
		try:
			manifest = json.loads(manifest_path.read_text())
		except (OSError, ValueError):
			continue
		if manifest.get("format") != 2 or manifest.get("name") == own_name:
			continue
		version = tuple(int(part) for part in manifest["version"].split("."))
		for provided in manifest.get("provides", []):
			library = provided.get("library")
			known = providers.get(library)
			if library and (known is None or known[1] < version):
				providers[library] = (manifest["name"], version)
	return {library: (name, ".".join(map(str, version))) for library, (name, version) in providers.items()}


def derive(staged, imports_dir, packages_dir, own_name, extra_needs, commands):
	"""files, provides, needs, commands of the staged tree"""
	files, provides, needed_libraries, modules, exports_needed = [], set(), set(), set(), set()
	for path in sorted(p for p in staged.rglob("*") if p.is_file() and p != staged / INFO_NAME):
		relative = path.relative_to(staged).as_posix()
		system = relative.startswith(SYSTEM_DIRECTORY + "/")
		if system:
			relative = relative[len(SYSTEM_DIRECTORY) + 1:]
			place = system_place_of(relative)
			if place is None:
				sys.exit("pkg_publish: %s/%s: not a place a system file may go (QKernel; bin/, sbin/, lib/, etc/, mods/ and a name"
					" of up to 12 characters; data/ but data/pkg/ and data/var/pkg/)" % (SYSTEM_DIRECTORY, relative))
		data = path.read_bytes()
		elf = is_elf(path)
		executable = elf and (elf_type(path) == "EXEC" or (elf_type(path) == "DYN" and os.access(path, os.X_OK))) \
			or (not elf and os.access(path, os.X_OK))
		next_boot = system and (relative == KERNEL_PATH or relative.startswith("mods/"))
		network_driver = system and relative.startswith("lib/net-")	# a module kept there (sbin/netmod)
		if next_boot or network_driver:
			executable = False
			if data[-96:-88] != SIGNATURE_MAGIC:
				sys.exit("pkg_publish: %s isn't signed (qossign sign): sbin/update would refuse it" % path)
		entry = {"path": relative, "size": len(data), "sha256": sha256_of(data), "executable": bool(executable)}
		if system:
			entry["system"] = True
		files.append(entry)
		# what QOS's own programs and libraries need; a system file on the data partition may be anything,
		# and a Linux program or library (run by bin/linux) needs Linux's: pkginfo.json says what package gives them
		if not elf or network_driver or (system and place != "volume") or is_linux_elf(path):
			continue
		# modules that come with their QKernel run with it, from the next boot: not on what runs now
		if next_boot and (staged / SYSTEM_DIRECTORY / KERNEL_PATH).exists():
			continue
		needed, soname = dynamic_of(path)
		if elf_type(path) == "DYN" and relative.startswith("lib/"):
			provides.add(soname or path.name)
		undefined, weak = dynamic_symbols(path)[1:]
		for name in needed:
			if ".so" in name:
				needed_libraries.add(name)
				continue
			exports = module_exports(imports_dir, name)
			if exports is not None and weak & exports and not undefined & exports:
				continue	# it also runs without that module
			modules.add(name)
			if exports is None:
				print("pkg_publish: %s: no import library for the module %s in %s" % (relative, name, imports_dir), file=sys.stderr)
				continue
			if not next_boot:	# (a module may call what programs can't, which pkg doesn't see; QKernel checks it)
				exports_needed.update(undefined & exports)
	providers = built_providers(packages_dir, own_name)
	needs = []
	for library in sorted(needed_libraries - provides):
		entry = {"library": library}
		if library in providers:
			entry["at_least"] = providers[library][1]
		needs.append(entry)
	needs += [{"module": name} for name in sorted(modules)]
	needs += [{"export": name} for name in sorted(exports_needed)]
	for entry in extra_needs:
		needs = [n for n in needs if need_key(n) != need_key(entry)]
		needs.append(entry)
	paths = [f["path"] for f in files]
	twice = sorted(set(p for p in paths if paths.count(p) > 1))
	if twice:
		sys.exit("pkg_publish: both a package file and a system file: %s" % ", ".join(twice))
	if commands is None:
		commands = [f["path"] for f in files if f["path"].startswith("bin/") and f["executable"] and not f.get("system")]
	return files, [{"library": name} for name in sorted(provides)], needs, commands


def need_key(entry):
	"""(kind, name) of a manifest entry"""
	kind = next(k for k in entry if k != "at_least")
	return kind, entry[kind]


INFO_NAME = "pkginfo.json"
INFO_KEYS = {"summary", "description", "category", "needs", "without_needs"}	# without_needs: texts, needs found in the files to leave out


def read_info(path):
	"""The packager's pkginfo.json (summary, description, category, needs),
	checked; {} when there is none"""
	if not path.exists():
		return {}
	try:
		info = json.loads(path.read_text())
	except ValueError as error:
		sys.exit("pkg_publish: %s: %s" % (path, error))
	if not isinstance(info, dict) or set(info) - INFO_KEYS:
		sys.exit("pkg_publish: %s: an object with only %s" % (path, ", ".join(sorted(INFO_KEYS))))
	for key in ("summary", "description", "category"):
		if key in info and not isinstance(info[key], str):
			sys.exit("pkg_publish: %s: %s isn't text" % (path, key))
	category = info.get("category", "")
	if category and not re.fullmatch(r"[a-z0-9-]{1,32}", category):
		sys.exit("pkg_publish: %s: category %s isn't 1 to 32 of a-z, 0-9 and '-'" % (path, category))
	without = info.get("without_needs", [])
	if not isinstance(without, list) or not all(isinstance(text, str) for text in without):
		sys.exit("pkg_publish: %s: without_needs isn't a list of texts" % path)
	needs = info.get("needs", [])
	if not isinstance(needs, list):
		sys.exit("pkg_publish: %s: needs isn't a list" % path)
	for entry in needs:
		kinds = [k for k in entry if k in KINDS.values()] if isinstance(entry, dict) else []
		if len(kinds) != 1 or set(entry) - {kinds[0], "at_least"} or (
				"at_least" in entry and (kinds[0] not in ("library", "package") or len(str(entry["at_least"]).split(".")) != 3)):
			sys.exit("pkg_publish: %s: a need %s isn't {KIND: NAME} or {library|package: NAME, at_least: MAJOR.MINOR.PATCH}"
				% (path, json.dumps(entry)))
	return info


def need_text(entry):
	kind = next(k for k in entry if k != "at_least")
	text = {v: k for k, v in KINDS.items()}[kind] + ":" + entry[kind]
	return text + (">=" + entry["at_least"] if "at_least" in entry else "")


SYSTEM_DIRECTORY = "system"
VOLUME_DIRECTORIES = ("bin", "sbin", "lib", "etc", "mods")
KERNEL_PATH = "QKernel"
SIGNATURE_MAGIC = b"QOS-SIGN"	# at the start of a signed file's trailer, its last 96 bytes
PKG_OWN_FILES = ("etc/links.conf", "etc/libpaths", "etc/update.new")


def system_place_of(path):
	"""'volume' (the QOS volume, through sbin/update), 'data' (the data partition) or None, as pkg's system_place_of"""
	if path == KERNEL_PATH:
		return "volume"
	parts = path.split("/")
	if any(part in ("", ".", "..") for part in parts) or "\\" in path:
		return None
	if parts[0] == "data":
		rest = "/".join(parts[1:])
		if rest == "pkg" or rest.startswith("pkg/") or rest == "var/pkg" or rest.startswith("var/pkg/"):
			return None
		return "data" if rest else None
	if len(parts) != 2 or parts[0] not in VOLUME_DIRECTORIES or path in PKG_OWN_FILES or len(parts[1]) > 12:
		return None
	if not all(" " < c < "\x7f" for c in parts[1]):
		return None
	return "volume"


def staged_path(staged, entry):
	"""Where a file of the manifest is in the staged tree"""
	return staged / SYSTEM_DIRECTORY / entry["path"] if entry.get("system") else staged / entry["path"]


def make_archive(staged, files):
	"""The .tar.gz of the staged files, made the same each time"""
	buffer = io.BytesIO()
	with gzip.GzipFile(fileobj=buffer, mode="wb", mtime=0) as compressed:
		with tarfile.open(fileobj=compressed, mode="w", format=tarfile.PAX_FORMAT) as archive:
			for entry in files:
				info = tarfile.TarInfo(entry["path"])
				info.size = entry["size"]
				info.mode = 0o755 if entry["executable"] else 0o644
				info.mtime = 0
				info.uid = info.gid = 0
				info.uname = info.gname = ""
				with open(staged_path(staged, entry), "rb") as file:
					archive.addfile(info, file)
	return buffer.getvalue()


def sign(manifest_bytes, key, workdir):
	"""manifest.sig: qossign's table and trailer for manifest_bytes"""
	if not QOSSIGN.exists():
		sys.exit("pkg_publish: no %s (cmake -S tools/qossign -B Output/qossign -G Ninja && cmake --build Output/qossign)" % QOSSIGN)
	temporary = workdir / "manifest.signed"
	temporary.write_bytes(manifest_bytes)
	subprocess.run([str(QOSSIGN), "sign", str(key), str(temporary)], check=True, stdout=subprocess.DEVNULL)
	signed = temporary.read_bytes()
	temporary.unlink()
	if signed[:len(manifest_bytes)] != manifest_bytes:
		sys.exit("pkg_publish: qossign changed the content")
	return signed[len(manifest_bytes):]


# ---- the management API ----

SIGNATURE_POLL_SECONDS = 3

def call(api, key, method, path, body=None, content_type="application/json"):
	request = urllib.request.Request(api.rstrip("/") + path, data=body, method=method,
		headers={"Authorization": "Bearer " + key, "Accept": "application/json", "User-Agent": "qos-pkg-publish/1"})
	if body is not None:
		request.add_header("Content-Type", content_type)
	try:
		with urllib.request.urlopen(request, timeout=60) as answer:
			return answer.status, json.loads(answer.read() or b"{}")
	except urllib.error.HTTPError as error:
		try:
			return error.code, json.loads(error.read() or b"{}")
		except json.JSONDecodeError:
			return error.code, {}


def multipart(fields, file_name, data):
	"""A multipart/form-data body (fields, then the file); its content type"""
	boundary = "qos-" + uuid.uuid4().hex
	lines = []
	for name, value in fields.items():
		lines.append(("--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n%s\r\n" % (boundary, name, value)).encode())
	lines.append(("--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"%s\"\r\n"
		"Content-Type: application/octet-stream\r\n\r\n" % (boundary, file_name)).encode())
	lines.append(data)
	lines.append(("\r\n--%s--\r\n" % boundary).encode())
	return b"".join(lines), "multipart/form-data; boundary=" + boundary


def failed(what, status, answer):
	error = answer.get("error", {})
	sys.exit("pkg_publish: %s: HTTP %d %s %s" % (what, status, error.get("code", ""), error.get("message", "")))


def upload_multipart(api, key, name, summary, version, uploads):
	"""Each file by POST /management/upload as multipart (the documentation's
	form; tools/bindist_mock.py takes several files per version this way)"""
	for file_name, data, file_type in uploads:
		body, content_type = multipart({"applicationId": name, "version": version, "fileType": file_type,
			"releaseNotes": summary}, file_name, data)
		status, answer = call(api, key, "POST", "/management/upload", body, content_type)
		if status not in (200, 201):
			failed("uploading " + file_name, status, answer)
		print("uploaded %s (%d bytes, %s)" % (file_name, len(data), file_type))


def upload_reserved(api, key, name, summary, version, uploads):
	"""The hosted service (as its open-source server) takes one file per
	version through /management/upload (JSON, base64; a second is 409
	CONFLICT). The large-file flow checks for an existing version only when
	it hands out an upload URL, so: an upload URL for every file first,
	while the version doesn't exist yet, then each file PUT to its URL,
	then each upload completed (each completion adds its file to the
	version). The service sets each file's type from its name's extension."""
	reserved = []
	for file_name, data, file_type in uploads:
		status, answer = call(api, key, "POST", "/management/upload/large-url", json.dumps({"applicationId": name,
			"version": version, "fileName": file_name, "fileSize": len(data),
			"contentType": "application/octet-stream"}).encode())
		if status not in (200, 201):
			failed("an upload URL for " + file_name, status, answer)
		reserved.append((file_name, data, answer["data"]))
	for file_name, data, place in reserved:
		request = urllib.request.Request(place["uploadUrl"], data=data, method="PUT",
			headers={"Content-Type": "application/octet-stream"})
		try:
			with urllib.request.urlopen(request, timeout=300) as answer:
				answer.read()
		except urllib.error.HTTPError as error:
			sys.exit("pkg_publish: storing %s: HTTP %d" % (file_name, error.code))
	for file_name, data, place in reserved:
		status, answer = call(api, key, "POST", "/management/upload/large-complete", json.dumps({"uploadId": place["uploadId"],
			"applicationId": name, "version": version, "fileName": file_name, "fileSize": len(data),
			"checksum": sha256_of(data), "releaseNotes": summary}).encode())
		if status not in (200, 201):
			failed("completing " + file_name, status, answer)
		print("uploaded %s (%d bytes)" % (file_name, len(data)))


def enable_version(api, key, name, version, wait):
	"""Enables the version. A tenant can have BinDist check signatures first:
	SIGNATURE_PENDING (asked again, for wait seconds at most) until it has,
	SIGNATURE_REQUIRED when the check failed."""
	give_up = time.monotonic() + wait
	is_waiting = False
	while True:
		status, answer = call(api, key, "PATCH", "/applications/%s/versions/%s" % (name, version),
			json.dumps({"isEnabled": True}).encode())
		if status == 200:
			print("enabled %s %s" % (name, version))
			return
		error = answer.get("error", {})
		if status != 409 or error.get("code") != "SIGNATURE_PENDING":
			for problem in (error.get("details") or {}).get("problems", []):
				print("pkg_publish: %s: %s" % (problem.get("fileName"), problem.get("problem")), file=sys.stderr)
			failed("enabling the version", status, answer)
		if time.monotonic() + SIGNATURE_POLL_SECONDS > give_up:
			sys.exit("pkg_publish: %s %s is uploaded, not enabled: its signature is still being checked after %d seconds"
				% (name, version, wait))
		if not is_waiting:
			print("waiting for BinDist to check the signature", flush=True)
			is_waiting = True
		time.sleep(SIGNATURE_POLL_SECONDS)


def publish(api, key, name, summary, tags, customers, version, uploads, enable, method, signature_wait):
	application = {"applicationId": name, "name": name, "description": summary, "tags": tags}
	if customers:
		application["customerIds"] = customers
	status, answer = call(api, key, "POST", "/management/applications", json.dumps(application).encode())
	if status not in (200, 201, 409):
		failed("creating the application", status, answer)
	(upload_reserved if method == "reserved" else upload_multipart)(api, key, name, summary, version, uploads)
	if enable:
		enable_version(api, key, name, version, signature_wait)


def package_version(upstream, revision):
	"""The package's semver version: upstream's with PATCH * 100 + revision"""
	parts = upstream.split(".")
	if len(parts) == 2:
		parts.append("0")
	if len(parts) != 3 or not all(part.isdigit() for part in parts):
		sys.exit("pkg_publish: upstream version %s isn't MAJOR.MINOR.PATCH or MAJOR.MINOR: map it to one" % upstream)
	if not 0 <= revision <= 99:
		sys.exit("pkg_publish: --revision must be 0 to 99")
	return "%d.%d.%d" % (int(parts[0]), int(parts[1]), int(parts[2]) * 100 + revision)


def main():
	parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
	parser.add_argument("name")
	parser.add_argument("upstream", help="the upstream version: MAJOR.MINOR.PATCH or MAJOR.MINOR")
	parser.add_argument("staged", type=pathlib.Path)
	parser.add_argument("--signature-wait", type=int, default=300, metavar="SECONDS",
		help="how long to wait for BinDist to check the signature before the version can be enabled (default 300)")
	parser.add_argument("--revision", type=int, default=0, help="QOS's rebuild of that upstream version, 0 to 99")
	parser.add_argument("--product-prefix", default="")
	parser.add_argument("--product-suffix", default="")
	parser.add_argument("--summary", help="one line; else pkginfo.json's")
	parser.add_argument("--info", type=pathlib.Path, help="the packager's pkginfo.json, if not STAGED_DIR/pkginfo.json")
	parser.add_argument("--release", default="qos-1")
	parser.add_argument("--arch", default="x86_64")
	parser.add_argument("--needs", nargs="*", default=[])
	parser.add_argument("--command", dest="commands", action="append")
	parser.add_argument("--packages", type=pathlib.Path, default=ROOT / "Output" / "packages",
		help="the packages made before: a library one of them provides is needed at least in its newest version there")
	parser.add_argument("--imports", default=str(ROOT / "Output" / "x86_64"), help="where the modules' import libraries are")
	parser.add_argument("--signing-key", type=pathlib.Path, default=DEFAULT_KEY)
	parser.add_argument("--out", type=pathlib.Path)
	parser.add_argument("--api", help="the API's base, up to and with /v1")
	parser.add_argument("--admin-key", default=os.environ.get("BINDIST_ADMIN_KEY"))
	parser.add_argument("--keep-disabled", action="store_true")
	parser.add_argument("--upload", choices=("reserved", "multipart"), default="reserved",
		help="reserved: the large-file flow, every file's URL first (the hosted service); multipart: as documented")
	parser.add_argument("--customer", dest="customers", action="append", default=[],
		help="a customer id that may see a new application (a customer key sees only its own)")
	arguments = parser.parse_args()
	if not re.fullmatch(r"[a-z0-9][a-z0-9-]{2,49}", arguments.name):
		sys.exit("pkg_publish: %s: not a package name (3 to 50 of a-z, 0-9, '-', not starting with '-': pkg's and"
			" BinDist's rule)" % arguments.name)
	arguments.version = package_version(arguments.upstream, arguments.revision)

	staged = arguments.staged.resolve()
	info = read_info(arguments.info or staged / INFO_NAME)
	extra_needs = info.get("needs", []) + [need_from_text(text) for text in arguments.needs]
	files, provides, needs, commands = derive(staged, arguments.imports, arguments.packages, arguments.name, extra_needs,
		arguments.commands)
	for left_out in map(need_from_text, info.get("without_needs", [])):
		if left_out not in needs:
			sys.exit("pkg_publish: %s: without_needs names %s, which no file needs" % (INFO_NAME, json.dumps(left_out)))
		needs.remove(left_out)
	summary = arguments.summary if arguments.summary is not None else info.get("summary", "")
	for provided in provides:
		provided["version"] = arguments.version
	if not files:
		sys.exit("pkg_publish: %s has no files" % staged)
	archive = make_archive(staged, files)
	archive_name = "%s-%s.tar.gz" % (arguments.name, arguments.version)
	manifest = {"format": 2, "name": arguments.name, "version": arguments.version, "upstream": arguments.upstream,
		"revision": arguments.revision, "release": arguments.release,
		"arch": arguments.arch, "summary": summary, **{key: info[key] for key in ("description", "category") if info.get(key)},
		"provides": provides, "needs": needs, "commands": commands,
		"archive": {"name": archive_name, "size": len(archive), "sha256": sha256_of(archive)}, "files": files}
	manifest_bytes = (json.dumps(manifest, indent=1) + "\n").encode()
	out = arguments.out or ROOT / "Output" / "packages" / ("%s-%s" % (arguments.name, arguments.version))
	out.mkdir(parents=True, exist_ok=True)
	signature = sign(manifest_bytes, arguments.signing_key, out)
	(out / archive_name).write_bytes(archive)
	(out / "manifest.json").write_bytes(manifest_bytes)
	(out / "manifest.sig").write_bytes(signature)
	print("%s: %d files, provides %s, needs %d (%s)" % (out, len(files), " ".join(p["library"] for p in provides) or "nothing",
		len(needs), " ".join(need_text(n) for n in needs if "export" not in n)))
	if arguments.api:
		if not arguments.admin_key:
			sys.exit("pkg_publish: --api needs --admin-key or BINDIST_ADMIN_KEY")
		product = arguments.product_prefix + arguments.name + arguments.product_suffix
		publish(arguments.api, arguments.admin_key, product, summary,
			["qos-pkg", arguments.release, arguments.arch], arguments.customers, arguments.version,
			[(archive_name, archive, "MAIN"), ("manifest.json", manifest_bytes, "CONFIGURATION"),
			 ("manifest.sig", signature, "CONFIGURATION")], not arguments.keep_disabled, arguments.upload, arguments.signature_wait)


if __name__ == "__main__":
	main()
