# Packages

QOS's packages: published on BinDist (https://docs.bindist.eu), fetched and
installed on QOS by `pkg`, a draft. The research behind the choice of
BinDist ("option E") is in `Output/ports/pkgresearch/REPORT.md` (not
committed).

Code: `Src/user/libraries/bindist/` (the API client, `libbindist.a`),
`Src/user/pkg/` (the package manager, `sbin/pkg`), `ports/libsolv.sh`
(the resolver's library), `tools/pkg_publish.py` (making and uploading a
package), `tools/bindist_mock.py` (a stand-in for the service),
`tools/pkg_test/` (two test packages), the host tests `bindist` and `pkg`
(`tools/tests/run.sh bindist pkg`).

## What is decided (the user's choices)

- **One BinDist application (product) per package**, its id the package's
  name (3 to 50 of `a-z`, `0-9`, `-`, BinDist's rule). Applications are
  tagged `qos-pkg`, the QOS release (`qos-1`) and the architecture
  (`x86_64`).
- **Release and arch are never in the version.** A BinDist version is the
  package's own version, semver (below). Releases and archs are kept
  apart by account (tenant): each QOS release gets an account, and an arch
  an account of its own, or, if one account holds several archs, products
  named with a prefix or suffix (`x86-64-curl`, `curl-e350`: the settings'
  `product-prefix` and `product-suffix`; by default the product is the
  package's name). The manifest still names release and arch, and `pkg`
  refuses a manifest for another.
- **A public, read-only customer key per QOS release**, shipped in the
  image (`etc/bindist.conf`, below).
- **A version is a package**, with these files:
  - `NAME-VERSION.tar.gz`: the files relative to the package's directory
    (`bin/hello`, `lib/libgreet.so`, `share/...`);
  - `manifest.json`: name, version, release, arch, summary, optionally
    a description and a category (the packager's `pkginfo.json`, below),
    what it provides and needs (below), its commands, the archive's size and
    SHA-256, every file with size, SHA-256 and executable mark;
  - `manifest.sig`: QOS's signature of `manifest.json`;
  - later perhaps `README.md`.

  `pkg` goes by file **name**, never by BinDist's file type (the service
  sets the type of a large upload from the name's extension: `manifest.sig`
  becomes MAIN).
- **A local cache** on the data partition; resolving works offline from it.
- **Packages are self-contained** in `data/pkg/NAME/{bin,lib,share}`;
  QKernel finds a program's libraries in its own directory, `../lib`
  beside a `bin` directory, `lib/`, then the directories of `etc/libpaths`
  (`Docs/SharedLibraries.md`).
- **Downloads go to `/tmp`** (the program's own memory layer,
  `Docs/FsLayers.md`): nothing half-fetched lands on the data partition
  (below, "Memory").
- **Resolving with an existing library**, not our own: libsolv (below).
- **System files** (2026-12-23): a package may put files outside its
  directory, at their path from the root (`"system": true` in the
  manifest), for `bin/linux` and for collections of base files (the Linux
  loader and libraries, a CA bundle). On the QOS volume in `bin/`, `sbin/`,
  `lib/` and `etc/`, through `sbin/update`, which checks each file against
  the package's **signed manifest** (not the file's own signature, so
  unsigned files such as those of `etc/` can go too); on the data
  partition anywhere but `data/pkg/` and `data/var/pkg/`, written by `pkg`.
  A package that replaced a file that was there before (not another
  package's: `bin/linux` of the image) **can't be removed**, only upgraded.
  Below, "System files".
- **QKernel and modules as system files** (2026-12-29): `QKernel` and
  `mods/NAME` too, in the package `qos-system`, installed over the old ones
  at once and used from the next boot (the simple way of three; not built:
  the whole set held back and put in place at the restart, and two copies
  of the system). "QKernel and the modules", below.

## The manifest's needs and provides

Format 2 (`manifest.h`; `pkg` refuses format 1, where they were text):
every entry is an object of one kind, `library`, `module`, `export` or
`package`, and libraries and packages can have a version:

    "provides": [{"library": "libgreet.so", "version": "1.2.0"}],
    "needs": [{"library": "libgreet.so", "at_least": "1.2.0"}, {"library": "libz.so"},
              {"module": "fs"}, {"export": "_ZN2fs4readE..."}, {"package": "zlib", "at_least": "1.3.100"}]

- A provided library's `version` is the package's own unless given.
- A need's `at_least` (`MAJOR.MINOR.PATCH`) is the lowest version that
  will do: `pkg_publish.py` puts there the version of the package it was
  built against (the newest one made in `Output/packages` that provides
  that library), as Debian's shlibs do. No upper bound: a library that
  breaks its ABI changes its SONAME (`libgreet.so.2`), so it is a
  different name.
- Modules and exports have no version (QOS gives modules none). The
  system's libraries (`lib/`, the non-package lines of `etc/libpaths`)
  have none either: libsolv takes a provide without a version as every
  version, so a need of a system library with `at_least` is met by any.
- In `pkg`'s records and output they are text: `so:libgreet.so>=1.2.0`,
  a provided `so:libgreet.so=1.2.0`, `module:fs`, `export:...`,
  `package:zlib>=1.3.100`.

## The packager's pkginfo.json

What the files can't tell comes from an optional `pkginfo.json` the
packager writes beside the package's files (the root of the staged tree,
or `pkg_publish.py --info FILE`); it isn't put into the archive, its
contents go into the signed `manifest.json`:

    {"summary": "one line",
     "description": "what it is, any length, lines",
     "category": "net",
     "needs": [{"package": "ca-certificates"}, {"library": "libz.so", "at_least": "1.3.100"}]}

- `summary` (one line; `--summary` wins), `description` and `category`
  (1 to 32 of `a-z`, `0-9`, `-`; free, not a fixed list) become the
  manifest's fields of those names; both are optional there too.
- `needs` in the manifest's form: added to what the ELF files give, or
  replacing a derived one of the same kind and name (a higher
  `at_least`); `--needs` comes after.
- `pkg info` shows the newest version's category and description;
  `list`/`search TEXT` also look in the description and match a
  category by name.

## Choices made here (each can be changed)

- **Package versions and revisions:** a version is strict semver
  `MAJOR.MINOR.PATCH` (`pkg` refuses a manifest with anything else), and a
  QOS rebuild of the same upstream version puts its revision into the
  patch number: `PATCH * 100 + REVISION` (upstream 1.3.1: the first build
  1.3.100, a rebuild 1.3.101; upstream 1.3.2: 1.3.200). The manifest keeps
  `upstream` and `revision` besides, and `pkg info` shows them. Why this
  one:
  - BinDist orders versions by semver (`versionPolicy.ts`:
    `toComparableVersion`: strict semver, zero padding and missing parts
    allowed); one version it can't order (`1.3.1.2`, four parts) turns the
    whole list's order alphabetical; its version pattern
    `^[a-zA-Z0-9._-]+$` refuses build metadata (`1.3.1+qos.2`, tried on the
    hosted service: `fails to match the required pattern`), and semver
    ignores build metadata when it orders anyway;
  - a prerelease (`1.3.1-qos.2`) sorts before `1.3.1` itself, and libsolv
    reads `-` as rpm's version-release separator;
  - plain numbers in the patch order the same in BinDist, in libsolv
    (`pool_evrcmp_str`) and anywhere else.

  Its costs: the displayed version isn't upstream's (hence `upstream` in
  the manifest); at most 99 rebuilds of one upstream version; an upstream
  version that isn't numeric (`1.3.1a`, a date with letters) needs a
  mapping by the packager. Bumping the patch by one per rebuild instead
  would collide with upstream's next patch release.
- **`libbindist` is static** (`libbindist.a`, linked into `pkg`): `lib/` on
  the QOS volume has 25 places, `libbindist.so` has 13 characters (the QOS
  format allows 12), and only `pkg` uses it. A shared one could go to
  `data/lib` once a second program uses it.
- **`pkg` is in `sbin/`** (`DAEMON_PROGRAMS`; the user's choice,
  2026-12-23): `pkg list`, `info` and `update` work from any clearance, but
  linking a package's commands (`etc/links.conf`) and libraries
  (`etc/libpaths`, both of clearance 4 on the image) takes `sudo pkg ...`
  from clearance 5, and `sudo` runs it with clearance 3. In `data/bin` (where it was
  first, to keep a place free on the QOS volume) anyone may replace the
  file, and the next `sudo pkg` would run that with clearance 3; `sbin/` is
  signed and only lower clearances may change it. Everything else it writes is
  on the data partition.
- **The settings file** is `data/etc/bindist.conf` if there is one (a
  test, a mirror), else `etc/bindist.conf`, or `--config FILE`. The
  installer's CD brings `Src/bindist.conf` (the user's choice: its key only reads, so
  it isn't a secret). It isn't in `DATA_FILES`, so `build.sh data` leaves a machine's own alone.

      url      https://api.bindist.eu/v1   the API's base, with /v1
      key      TENANT.SECRET                the read-only customer key (never printed)
      release  qos-1                        which builds are this system's
      arch     x86_64
      product-prefix  x86-64-               optional: when one account holds several archs
      product-suffix  -e350                 optional, likewise
      channel  Test                         optional: X-Channel, disabled versions too
      ca       /data/etc/ssl/cert.pem       optional: the CA bundle for HTTPS

## HTTPS: the CA bundle

`/etc/ssl/cert.pem` (OpenSSL's path, and curl's built-in one since
2026-12-24, `ports/curl.sh`; ELinks reaches it through the link `etc/ssl`
-> `data/etc/ssl`, `Docs/TextBrowser.md`) isn't on the image. `libbindist` uses curl's default unless the settings name `ca`.
For the test against the real service the build machine's bundle
(`/etc/ssl/certs/ca-certificates.crt`, 170KB) was copied to
`data/etc/ssl/cert.pem` on the test disk (mtools) and named by `ca`: libcurl
with OpenSSL checked `api.bindist.eu`'s and the storage's certificates with
it. For releases a decision is open: a bundle in `etc/` costs one of its 25
places; on the data partition (`data/etc/ssl/cert.pem`, also what the link
`etc/ssl` leads to) none, but every machine needs one put there and kept
up to date.

## The API client: libbindist

`Src/user/libraries/bindist/include/bindist/`: `types.h` (the records and
`Error`), `settings.h`, `client.h`, `responses.h` (the JSON answers,
pure), `sha256.h` (libcrypto). On libcurl (`lib/libcurl.so`), OpenSSL's
libcrypto (SHA-256), sajson (`third_party/sajson`), the module `fs`, and
libstdc++.a (the port `libstdcxx`: `std::map`'s tree code).

| Call | API |
|---|---|
| `Client::applications({.tags, .search})` | `GET /v1/applications`, every page; only applications with every tag (the service matches any of them) |
| `application(id)` | `GET /v1/applications/{id}` |
| `versions(id)` | `GET /v1/applications/{id}/versions` (with `channel Test`: disabled ones too) |
| `files(id, version)` | `GET .../versions/{v}/files`, by `order` |
| `download_link(id, version, file_id)` | `GET /v1/downloads/url` |
| `share_link(id, version, file_id, minutes)` | `POST /v1/downloads/share` |
| `download(link, path, expected)` | the file behind the URL, streamed to `path` in pieces of 256KB, size and SHA-256 checked (the link's own unless given), stopped as soon as it is bigger; nothing left at `path` on failure |
| `fetch(link, max_bytes, expected)` | the same into memory (manifests) |

Every call answers with `bindist::Result<T>` (`std::expected<T, Error>`;
`Error`: kind SETTINGS, NETWORK, SERVICE (with the HTTP status and the
API's code), RESPONSE, FILE, SIZE, CHECKSUM, and a message); no
exceptions. One libcurl handle per `Client`, kept between calls. The key
goes only to the API (`Authorization: Bearer TENANT.SECRET`: the hosted
service refuses the secret without its tenant id); a download URL is
fetched without it (a pre-signed storage URL refuses a second
authorisation).

**The documentation and the service differ.** The hosted service answers
as the open-source server's source (bindist-terraform `cb8a27d`) does,
not as the documentation shows; the client reads both:

| | documentation | hosted service and server source |
|---|---|---|
| pagination | `cursor`, `data.pagination {hasMore, nextCursor}` | `page`, `meta.pagination {page, limit, total, hasNext}` (20 by default, 100 at most) |
| tag filter | `tag` | `tags` (comma-separated, any of them) |
| download URL | `data.downloadUrl` | `data.url` |
| checksum | `sha256:HEX` | `HEX` |
| share URL | `/v1/downloads/share/{token}` | `/v1/downloads/d/{token}` |
| upload | multipart (`applicationId`, `version`, `fileType`, `file`) | JSON, the file in base64 (`fileContent`); multipart is refused (`Invalid JSON in request body`) |
| several files per version | yes | not through `upload`: a second upload of a version is `409 CONFLICT` |
| visibility | | a customer key sees only applications whose `customerIds` list its customer |

**Several files per version on the hosted service:** the large-file flow
checks for an existing version only when it hands out an upload URL
(`large-url`), not when an upload completes (`large-complete`). So
`pkg_publish.py` asks for an upload URL for every file first, while the
version doesn't exist yet, then PUTs each file and completes each upload:
the version then has all three files (tested, below). This leans on how
the service happens to check, not on a documented promise: if it changes,
the alternatives are one file per version (the manifest with its
signature appended, `qossign`'s own format, as one file, and the archive
in a second version or application), or a change to the service.

**No answer in time.** BinDist runs on serverless functions, which start slowly
when nobody used them for a while: a GET without an answer within 10 s is made
again, four times in all, and so is any request whose connection takes that long.
A download that has begun may stall for 60 s.

## The package manager: pkg

    pkg [--config FILE] [--verbose] update | list [TEXT] | search TEXT | info NAME | install NAME...
        | remove NAME... | autoremove | upgrade [NAME...] | verify [NAME...] | files NAME | owner PATH

A name `ubuntu:NAME` is one of Ubuntu's packages ("Ubuntu's packages",
below), in the same commands; what follows here is about QOS's own.

- **update:** the applications tagged with the release and arch (every
  page) whose ids have the settings' product prefix and suffix (the rest
  is the package's name), per package its versions (one that isn't
  `MAJOR.MINOR.PATCH` is reported and left out); for a version not seen before, its
  file list, `manifest.json` and `manifest.sig` (fetched into memory,
  their sizes and BinDist's SHA-256 checked), the signature checked, the
  manifest's name, version, release and arch compared with what BinDist
  says; kept in the cache. A version that is gone, inactive or disabled
  is marked withdrawn; a package no longer listed gets all its versions
  withdrawn, which is said once. A refused version (not a QOS package, a bad signature or
  manifest, a version that isn't `MAJOR.MINOR.PATCH`) is reported and
  left out (only counted, "5 versions refused"; why with `pkg --verbose
  update`), and is asked for again at the next `update`; it doesn't make
  `update` fail: only what keeps the cache from being up to date does (the
  network, the service, writing the cache), exit code 1.
- **list / search / info:** from the cache; `info` lists every version
  with its needs, provides and commands, and what is installed.
- **install:** resolved (libsolv) from the cache: the newest versions
  whose needs are met, dependencies first; then per package, one at a
  time: the archive fetched into `/tmp`, checked, unpacked, the links of
  its commands and its `etc/libpaths` line made, the record written. A
  package installed as a dependency and now asked for by name becomes
  explicit. `install --no-links NAME...`: the packages new here get no
  links, their commands are run as `/data/pkg/NAME/bin/CMD` (the record
  says `links no`, and an upgrade keeps it so).
- **install --reinstall NAME...:** the installed versions fetched and put
  in place again, for files that are gone or changed (`verify` shows
  them). No other package is installed or upgraded; whether the package
  was a dependency, has links or replaced files stays as it was.
- **remove:** refused while an installed package needs it ("needed by");
  says which dependencies are no longer needed. **autoremove** removes
  those (dependencies nothing installed by name needs).
- **upgrade:** every installed package (or those named) to its newest
  version, with what that needs; files of the old version that the new
  one hasn't are removed.
- **verify:** every installed file against the record's size, SHA-256
  and executable mark, and the links.
- **files / owner:** an installed package's files; which package a path is of.

### Signatures

`manifest.sig` is what `tools/qossign sign` appends to a file, without the
file: the block table and trailer (`qos/signed_file.h`, Monocypher's
BLAKE2b EdDSA, `Docs/Signing.md`). `pkg` checks it as `sbin/update` does
(`Src/cpp/signing/signed_file.cpp` and Monocypher compiled in): against
`etc/trusted_keys` (only while it is of clearance 0), release keys always,
development keys only when the key file lists one, so a release image
refuses packages signed with the development key. Manifests are checked
again whenever the cache is read. The manifest is the root of trust: it
holds the archive's SHA-256 and every file's; BinDist's checksum is
compared too, but trusted for nothing.

There are no keys for packages alone: the protection is a key file only
clearance 0 can write, so a second key file for packages would have to be on
the QOS volume as well (a decision).

### Installing: where things go

    data/pkg/NAME/...                 the package's files, as in its archive
    data/bin/COMMAND                  a link to each command (not with --no-links)
    etc/links.conf                    its line "data/bin/COMMAND data/pkg/NAME/bin/COMMAND"
    etc/libpaths                      the line data/pkg/NAME/lib, for a package with lib/
    data/var/pkg/lock                 the cache's lock (fs's file locks: shared to read, exclusive to change)
    data/var/pkg/packages/NAME/state  what update last saw
    data/var/pkg/packages/NAME/VERSION/{manifest.json, manifest.sig, files}
    data/var/pkg/installed/NAME       an installed package's record
    tmp/NAME-VERSION.tar.gz           pkg's own memory layer, while it installs

The records are text (`records.h`), a word and its values per line; the
cache's files are written to `NAME.new` and renamed (`files.h`). SQLite
can replace them behind `Cache` (`cache.h`).

Unpacking (`archive.h`): the archive is read from `/tmp` in pieces of
64KB, inflated by zlib (`lib/libz.so`) and read by a small tar reader of
ours (`tar_reader.h`: ustar, pax and GNU long names, header checksums;
links and special files refused; the port libarchive is only a 32-bit
static library inside `data/bin/tar`). Every file must be in the manifest
with its size; it is written to `PATH.pkgnew` and its SHA-256 checked;
only when all the manifest's files arrived (and nothing else) are they
renamed into place and marked executable. A refusal removes the
`.pkgnew` files.

**Making commands reachable.** `$PATH` is `/bin:/sbin:/data/bin:...` (the
module `userenv`); a package's own `bin/` isn't in it. The options:

| | | costs |
|---|---|---|
| a link in `etc/links.conf` (**built**, 2026-12-23) | `fs` follows it; `sh` follows the links of a command before it starts it (`programs.cpp`, `followed`), so QKernel starts `data/pkg/NAME/bin/CMD` itself and finds its `../lib` | only where nothing else is (another file there is left, with a warning); `etc/links.conf` must be writable by `pkg`'s clearance (on the image clearance 4: from clearance 5, as over ssh, the links aren't made, with a warning); a program started by another way than `sh` (`posix_spawn` with the link's path) runs with the link's directory for its libraries |
| a launcher script in `data/bin` (built first, replaced) | `#!/bin/sh`, `# pkg: NAME`, `/data/pkg/NAME/bin/CMD $@` | one `sh` per run; `$@` splits arguments again (quoting is lost); `pkg` replaces such a launcher of a package's with its link |
| the program copied to `data/bin` | no `sh` | twice the space; its `../lib` is `data/lib` |
| `data/pkg/*/bin` in `$PATH` | nothing written | a change in `userenv` (the initial `PATH`), a directory per package to search |

**Libraries of one package for another's programs:** a package with a
`lib/` gets the line `data/pkg/NAME/lib` in `etc/libpaths` (taken out on
remove), written in place (the QOS volume's `etc/` has no room for a
second file). Other ways: copy the libraries into `data/lib` (already
listed; space twice, name conflicts) or a second, data-partition list of
directories for QKernel (a kernel change).

### System files

A file of the manifest with `"system": true` has its path from the root,
not from `data/pkg/NAME/` (`manifest.h`, `system_place_of`):

| place | path | who writes it |
|---|---|---|
| the QOS volume | `QKernel`, or `bin/`, `sbin/`, `lib/`, `etc/` or `mods/` and a name of up to 12 characters (the QOS format's; one level), not `etc/links.conf`, `etc/libpaths` (`pkg` writes them line by line) or `etc/update.new` (`update`'s) | `sbin/update` (clearance 1), asked by `pkg` |
| the data partition | `data/...`, not `data/pkg/...` or `data/var/pkg/...` | `pkg` itself, as its other files (`.pkgnew`, checked, renamed) |

A system file and a file of the package's directory can't share a path
(the archive holds both by their manifest path). Commands are only files
of the package's directory; a system file in `bin/` is reached as any
other there. Libraries in a system `lib/` don't add a line to
`etc/libpaths` (`lib/` is searched anyway).

**Installing.** Before anything is unpacked: a system file another
installed package has refuses the install ("/bin/linux is linux's"); one
that exists and wasn't this package's (an older version's) is
**replaced**, and the record lists it (`replaced bin/linux`). A package
with files for the QOS volume needs `pkg` with clearances 0 to 3 (`sudo pkg`),
else it is refused before anything is written. The archive is unpacked
as usual, files for the QOS volume into `pkg`'s own `/tmp`
(`tmp/system/PATH`, `layout::SYSTEM_STAGING`); each of those is then sent
to `update`'s daemon (`system_files.h`) with the version's `manifest.json`
and `manifest.sig` from the cache, and removed from `/tmp`. The signed
manifest is kept with the record (`data/var/pkg/manifests/NAME/`), for
removing the files later when BinDist and the cache no longer have that
version. If `update` refuses a file, the record is still written and the
install reports the file (`pkg verify` shows it; installing again sends it
again).

**`update`'s side** (`Src/user/update/installing.cpp`, requests in
`protocol.h`): `package-file TARGET SIZE MANIFEST SIGNATURE` followed by
the manifest, its signature and the file. It refuses a caller of a clearance
above 3, a target that isn't a place on the QOS volume, a manifest whose
signature isn't valid against `etc/trusted_keys` (only while that is of
clearance 0; development keys only when the key file lists one, as for
modules), a manifest that doesn't list TARGET as a system file, and a file
whose size or SHA-256 isn't the manifest's (SHA-256 of its own,
`Src/cpp/signing/sha256.cpp`, FIPS 180-4: `update` has no OpenSSL). Then
it writes `etc/update.new`, marks it executable if the manifest says so,
reads it back and renames it over TARGET. A library replaced this way is used by the
programs started once no program has the old one loaded, larger or not
(`Docs/SharedLibraries.md`, "When the program ends"). The file is then of clearance 1
(`update`'s: `fs` gives a file its creator's clearance and has no export to
change it), so only clearances 0 and 1 change it afterwards: `bin/linux` from
a package can't be replaced from clearance 2 to 5 as the image's (clearance 4)
could. `package-remove TARGET MANIFEST SIGNATURE` removes TARGET if the
signed manifest lists it and the file there is the listed one (size and
SHA-256); a TARGET that isn't there is removed already. `update` reads
the manifest with `pkg`'s own `manifest.cpp` (no `std::set` in it: `update`
doesn't link libstdc++'s library).

**Removing and upgrading.** `remove` (and `autoremove`, which skips it)
refuses a package with replaced files, before anything is removed:
"it replaced what was there before (/bin/linux): it can be upgraded, not
removed". Otherwise system files go as the package's other files, those
on the QOS volume through `update` with the installed manifest, those on
the data partition by `pkg`, with directories left empty up to `data/`;
if any stays, the record stays too. An upgrade removes the system files
of the old version that the new one hasn't, also one that replaced the
image's (2026-12-30: `bin/temperature`, now a package of its own), before it
installs the new ones: `bin/` and `sbin/` are full. A `pkg` before 0.1.3 left
it there, off its records; a version that leaves a file out therefore needs
`{"export": "pkg:removes_dropped_files"}`, which only a newer `pkg` says the
running system has (`running_system.cpp`), so an older one holds it back.
Otherwise a replaced file stays replaced in the new version.

**Publishing:** in the staged tree, `system/` holds the system files at
their path (`system/bin/linux`, `system/data/linux/lib/libc.so.6`);
`pkg_publish.py` checks the places as `pkg` does, refuses a path that is
both, and derives needs only from QOS's own ELF files (the package's and
the system files on the QOS volume), not from those on the data partition
nor from Linux programs and libraries anywhere in the package (no QOS note,
Linux's loader or glibc): they need Linux's, which `pkginfo.json` names as
packages.

**Packages of the system** (on the test tenant, 2026-12-24): `linux`
(`bin/linux`), `linux-runtime` (the Linux loader and glibc's libraries
in `data/linux`, from Ubuntu 24.04, with the LGPL's source pointer), and
`qos-bin`, QOS's own programs of `bin/` but `linux`: staged by
`tools/pkg_stage_bin.sh` from the build (`PROGRAMS` that aren't
`DAEMON_PROGRAMS`, so a new program of `bin/` joins it by itself).

**QKernel and the modules** are the package `qos-system`
(`tools/pkg_stage_system.sh`, which signs QKernel), but every driver a machine may
not need is a package `driver-NAME`, but the network drivers, which are in `lib/` (`tools/pkg_stage_drivers.sh`,
`Docs/HardwareSupport.md`), the programs of `sbin/`
the package `qos-sbin` (`tools/pkg_stage_sbin.sh`), but `pkg`, `update` and `netmod`
the package `pkg` (`tools/pkg_stage_pkg.sh`). Never in them: `probe`,
`probed` and `nettermd`, which a machine may be without on purpose.

- besides the manifest's signature, `update` checks the file's own, as for
  `update FILE mods/NAME` and `update FILE QKernel`, and installs it the same
  way (`Docs/Signing.md`). `pkg_publish.py` refuses an unsigned one;
- QKernel goes first; if it is refused, nothing of the package is installed
  or recorded, so it can be tried again. A module that is refused stays the old one, the
  others are installed (`pkg verify` shows it). QKernel can't be removed;
- on the disk QKernel is without its signature, so the record has the size
  and SHA-256 of its content, which `verify` compares;
- `pkg` ends with "restart to use the new QKernel and modules: sudo
  reboot"; it doesn't restart;
- **needs:** the modules' own needs aren't in the manifest when QKernel is
  in the package (they run together, from the next boot). A program's are,
  against the system that runs now: it is used at once. So programs that
  need a new export are refused until `qos-system` is upgraded and the
  machine restarted; that is why they are packages of their own. Not
  checked: an export that the new modules no longer have and an installed
  program still needs. So **an export that changes gets its new form beside
  the old one**, which stays, deprecated, for the programs built before
  (`Src/modules/fs/deprecated.h`: `fs`'s 32-bit offsets);
- **`pkg` and `update` run on the old `fs` and the new one**, since they
  bring it: `cmake/FsOldOrNew.cmake` and
  `Src/cpp/interfaces/fs_old_or_new.cpp` (both exports imported weakly, the
  one that is there called). An export that changes later and that they use
  needs the same;
- when a package needs something new of `pkg` or `update`, publish `pkg`
  first, in a form the older one can install, and raise `NEEDS_PKG`. The
  `update` daemon is the new one only after a restart. `pkg`'s need of
  `fs::replace_kernel` is left out (`without_needs` in its `pkginfo.json`):
  a `pkg` from before takes an export only clearance 1 may call for missing;
- so a machine from before all this: `pkg install pkg`, restart, `pkg
  install qos-system`, restart, `pkg install qos-sbin`. (`qos-system` 0.1.0
  and 0.1.1 had `sbin/` programs too: where one of them is installed, `pkg`
  refuses the other packages' same files until it is upgraded.)
- **a boot that needs new programs** (`mods/startup` starting `bin/login`,
  2026-12-30) takes two versions: the first with the new QKernel and modules
  but the old `startup`, the second with the new one and a need of the new
  `qos-bin` and `qos-sbin`. `pkg upgrade` takes the first by itself, and the
  rest after the restart. Tested so from 0.1.3 to 0.1.5, to the first login.
- **`qos-system` 0.1.10 mounts `/data` only by a line in `etc/mounts.conf`**
  (`Docs/PartitionedDisk.md`): a machine from before needs it before the
  restart, or homes and packages are out of reach until it is there. `pkg`
  doesn't add it.

Tested (64-bit, a copy of an installed disk, the mock, 2026-12-29):
installed, upgraded, restarted by `sbin/reboot` with the new QKernel and
`fs` running, `verify` intact before and after; refused: `remove`, QKernel
signed with an unknown key (nothing changed), a module changed after
signing (only it), a need the system hasn't, an unsigned QKernel at
publishing; the version after a refused one mended it. The way from before
`fs`'s 64-bit sizes too, with `pkg` alone. Not tested: a power
cut in the middle, a real machine.

**Tested** (64-bit, a copy of `Output/test64.img`, the mock on port 8766,
`sbin/probed` with clearance 2 running each step, 2026-12-23): `linux` (the
system files `bin/linux`, `Output/x86_64/linux.prt`, and
`data/linuxbase/lib/libbase.txt`): installed, `update` logged "installed
bin/linux (linux 1.0.0, signed with a development key)", `ls -l /bin`
showed `linux` of clearance 1, `files` (marked `(system)`), `verify` intact,
`remove` refused; `base` (`etc/basetest` new on the QOS volume, two files
in `data/basefiles`, `share/README` in its directory): installed, read
back, `owner /etc/basetest`, removed (`update` logged "removed
etc/basetest"), `etc/basetest` gone; `thief` (also `bin/linux`):
refused, "/bin/linux is linux's"; `linux` 1.0.1 (`libbase.txt` replaced by
`libnew.txt`): `upgrade` removed the old one, put the new one, `remove`
still refused; `pkg` run with clearance 4 for `base`: `update` refused its
`etc/` file ("only for clearances 0 to 3"), now refused by `pkg` before
anything is written.

### Memory: downloads in /tmp

`/tmp` is the program's own memory layer. Since 2026-12-23 its files are
blocks of pages of their own (`Docs/FsLayers.md`, the memory layer), not on
the kernel heap, and they count against the program's `DATA` limit together
with its heap. The archive is held there once, whole; it is read back in
64KB pieces, inflated with a 64KB buffer and written to the disk file by
file: there is no second copy of the archive, only those buffers (and up to
256KB of a file before a write). Before a download `pkg` compares the
archive's size with `/tmp`'s free room (what `pkg` may still use) and
refuses with a message when it doesn't fit.

So a 100MB archive (clang) costs about 100MB of `pkg`'s own memory while it
installs, nobody else's. Streaming from the network straight into the
unpacker would avoid even that copy, at the cost of checking the archive's
hash only after it is unpacked.

### The resolver: libsolv

Evaluated before writing one:

- **libsolv** (openSUSE, BSD-3-Clause, C; the SAT solver of zypper, dnf,
  mamba): its core needs nothing but the C library. Ported
  (`ports/libsolv.sh`, 0.7.42, pinned with its SHA-256): the core only,
  static, into the sysroot (`libsolv.a`, `<solv/*.h>`). It builds on
  picolibc and libposix without a patch. It adds some 380KB to `pkg`
  (482KB without, 862KB with). Its `Solvable` has a member named
  `requires`, a C++20 keyword: `solv.h` renames it while the headers are
  read.
- **resolvo** (Rust with C++ bindings): Rust code for QOS, which has no
  Rust target. **PubGrub**: implementations in Rust, Dart, Swift, Python;
  no maintained C or C++ one. **Boost.Graph** alone: an order, no choice
  of versions.

How QOS's needs map onto it (`resolver.cpp`): each installed package is a
solvable of the installed repository, each version not withdrawn one of
the available repository: its name, its version as EVR, arch `noarch`, a
provide `NAME = VERSION`, its provides (`so:libgreet.so = 1.2.0`) and its
needs as requires (`so:libgreet.so >= 1.2.0`, `so:libz.so`, `module:fs`,
`export:_ZN2fs4readE...`, `package:NAME` as the bare name, with `>=` when
it has `at_least`). The running system is one more installed
solvable, `(the running QOS)`, locked, providing the modules, the exports
programs may call, whichever their clearance (QKernel checks that when one starts;
QKernel's module `modules`, what
`lsmod` lists) and the libraries in `lib/` and in the non-package lines of
`etc/libpaths`, as far as a package needs them. Jobs: `SOLVER_INSTALL` by
name, `SOLVER_UPDATE` (by name, or all), `SOLVER_USERINSTALLED` for the
packages installed by name and the system, `SOLVER_ERASE` (uninstalling
allowed) to find what needs a package; `transaction_order` gives the
order, `solver_get_unneeded` the orphans. A plan that would remove
something is refused. Versions compare with libsolv's `pool_evrcmp_str`
everywhere, so `list` and the resolver agree; for the semver versions
with the revision in the patch number (above) that is plain numeric
order, the same as BinDist's. The interface (`resolver.h`) is ours.

Not mapped yet: conflicts and obsoletes (no field in the manifest).

## Ubuntu's packages

`pkg install ubuntu:ripgrep` installs from Ubuntu 24.04 ("noble" and
"noble-updates", main and universe, amd64; `Src/user/pkg/ubuntu/`), to run
through `bin/linux`. `pkg` reads Ubuntu's own lists and `.deb` files; apt and
dpkg aren't involved.

**Chosen by the user:** a prefix, so that a plain name stays a QOS package;
the files at Ubuntu's own paths under `/data/linux`, with dpkg's records, so
that apt and dpkg themselves may work there later; links in `data/bin` only
for the packages asked for by name.

- **update:** the suites' `InRelease` files over plain HTTP, as apt does;
  Ubuntu's signature on them is checked (RSA, `archive_key.h`: the 2018 archive
  key) and one older than the last is refused. They have each list's SHA-256:
  only a list that changed is fetched, and kept in `data/var/pkg/ubuntu/`
  with only the fields `pkg` uses (100MB of lists become 44MB). About 5 s the
  first time in QEMU.
- **search / list / info:** `search` covers both kinds of packages, by name and
  description; `list` shows, of Ubuntu's, the installed ones.
- **install / upgrade:** resolved by libsolv with Debian's rules (its own
  `Pool`), Recommends left out, dependencies marked automatic. A download is
  checked against the list's size and SHA-256. Compared with
  `apt-get -s install` on the same lists, 17 packages from `jq` to `gimp`:
  nothing that apt wouldn't install too, and less, for the reason below.
- **What QOS has already** (`from_qos.h`): the C library is `linux-runtime`'s
  and GCC's libraries are `linux-gcc-runtime`'s (installed when needed; not
  removable while an Ubuntu package needs them). Packages only install
  scripts use (`debconf`, `dpkg`, `systemd`, ...) count as there.
- **Files:** written as `PATH.dpkg-new` first and put into place when the whole
  package came. A file of another package, Ubuntu's or QOS's, is refused
  unless `Replaces` covers that version. `/bin`, `/lib` and `/sbin` go to `/usr`.
  Links are made relative, and refused when they leave `/data/linux`; hard
  links become copies. Set-user and set-group bits are dropped.
- **Configuration files** the user changed stay, the package's own beside them as
  `PATH.dpkg-dist`; `remove` keeps them too, and says so.
- **remove** takes along what only came for another package's sake and can't do
  without this one; it is refused while one asked for by name needs it.
- **Records:** `data/linux/var/lib/dpkg` (`status`, `info/`) and apt's
  `var/lib/apt/extended_states`, `pkg`'s only record of these packages; Ubuntu's
  `dpkg -l` reads them.
- **Settings:** `ubuntu-mirror URL` in `bindist.conf`; `off` for none.

**Trust.** Ubuntu's signature covers what is downloaded. The programs have no
QOS signature: they run with the user's rights or through `sudo`, never with
clearance 0 to 2, and get no JIT.

**Install scripts don't run** (they are kept in dpkg's `info/`), and `pkg` says
so for a package that has one; its state is then "unpacked" in dpkg's records.
What a script would have made is missing: `vim`'s program is
`vim.basic` (`ln -s /data/linux/usr/bin/vim.basic /data/bin/vim`), caches and
users aren't made. `bin/linux` shows a program only `/lib` and `/usr/lib`,
`/lib64` and `/usr/share` of `/data/linux`: scripts that start with
`#!/usr/bin/perl` or `#!/usr/bin/python3` don't start by themselves
(`python3 SCRIPT` does), and a program's `/etc` is QOS's.

**Tested** (2026-12-30): the host test `ubuntu`; 86 `.deb` files read as
`dpkg-deb` reads them; in QEMU on ext4, from Ubuntu's server: `git`, `python3`,
`perl`, `tmux`, `jq`, `ripgrep`, `sqlite3`, `tree`, `less` installed (72 packages in
19 s) and most of them run, `git`, `vim`, `python3` and their libraries upgraded from April 2024's
versions, `reinstall`, `verify`, `remove`, `autoremove`; made-up packages from a
local mirror for the refusals; `e2fsck` clean afterwards. Not on FAT32.

## Publishing: tools/pkg_publish.py

    python3 -I tools/pkg_publish.py NAME UPSTREAM_VERSION STAGED_DIR [--revision N] [--summary TEXT]
        [--release qos-1] [--arch x86_64] [--needs NEED...] [--command bin/X...] [--signing-key KEY]
        [--out DIR] [--api URL --admin-key KEY] [--customer ID...] [--product-prefix P] [--product-suffix S]
        [--upload reserved|multipart] [--keep-disabled] [--signature-wait SECONDS]

A name `pkg` wouldn't take is refused before anything is uploaded. The
version is computed from the upstream version and `--revision` (the
scheme above). From a staged tree it makes the archive (pax, sorted, owner
0, times 0: the same bytes each time), the manifest and its signature
(`qossign sign` on a copy, the appended part kept), into
`Output/packages/NAME-VERSION`. Provides and needs come from the ELF files
(`readelf`): a library in `lib/` is provided with the package's version; a
`DT_NEEDED` with `.so` the package doesn't provide is a library need, with
`at_least` the version of the package in `--packages` (default
`Output/packages`) that provides it, if one does; one without `.so` is a
module, and each undefined symbol that module's import library
(`Output/x86_64/libNAME.so`) defines is an export. `--needs` adds or
replaces one, in text (`package:zlib>=1.3.100`). The packager's
`pkginfo.json` (above) adds summary, description, category and needs. Commands:
the executables in `bin/`. With `--api` it creates the application (the
product `PREFIX` + `NAME` + `SUFFIX`; tags `qos-pkg`, release, arch;
`--customer` for the customers whose keys may see it; an existing
application is fine), uploads the three files (`reserved`: the large-file
flow above, what the hosted service needs; `multipart`: the documented
form), and enables the version. When the account has BinDist check
signatures first, that is refused until it has: `SIGNATURE_PENDING` is asked
again for `--signature-wait` seconds (300), `SIGNATURE_REQUIRED` ends it with
BinDist's reasons, the version uploaded but disabled. The admin key comes from `--admin-key` or
`BINDIST_ADMIN_KEY` (`TENANT.SECRET`).

`QOS_64=1 ./ports.sh nodejs` and `ports/linux-runtime/build.sh` stage the
packages `nodejs`, `linux-runtime` and `linux-gcc-runtime`, signed, in
`Output/ports/pkg/ports-stage` (publish `linux` first, `nodejs` last: it
needs the others' signed versions).

Missing: the same for the other ports, and a step that publishes; TOTP
for enabling, when an account has it; README.md.

## Testing

**Host tests** (`tools/tests/run.sh bindist pkg ubuntu`; `ubuntu`: Ubuntu's
signature on a real release file, Debian's versions and relations, lists, the
resolver, a `.deb`, paths): `bindist` (51 checks)
reads the documentation's examples and the server source's answers
(applications with cursor and page pagination, versions with and without
checksums, files in order, both download link shapes, share links, error
envelopes, broken JSON) and the settings file; `pkg` (94 checks): the
manifest (and what it refuses: `..`, absolute paths, capitals, unknown
needs, a need of two kinds, a module with a version, a category with
capitals, files twice, format 1, a version that isn't
`MAJOR.MINOR.PATCH`), description and category, needs in text and back,
version order (revisions in the patch number), product names with a
prefix or suffix, the tar reader on archives made in the test (ustar
prefix, pax path, fed in pieces of 1, 7, 512 and 100000 bytes; a link, a
bad checksum, a cut archive refused), the records, and the resolver on
libsolv (a version passed over for a missing module, a withdrawn one, a
cycle, upgrade, dependents, orphans; `at_least`: refused when no provider
is new enough, the provider that is chosen, an installed one too old
upgraded, a system library meeting any). It builds libsolv for the build
machine from the port's sources once (`Output/tests/libsolv`):
`QOS_64=1 ./ports.sh libsolv` first.

**The mock** (`tools/bindist_mock.py --store DIR [--style docs|server]
[--page-size 2]`): plain HTTP on 127.0.0.1, reached from QEMU's user
network at `http://10.0.2.2:8765/v1`; keys `mock.customer` (read-only)
and `mock.admin`; answers as documented or as the service does; takes
multipart and JSON uploads and the large-file flow; pre-signed URLs refuse
an `Authorization` header as S3 does.

**End to end in QEMU, against the mock** (64-bit, a copy of
`Output/test64.img`, `sbin/probed` on a forwarded port, the commands run
through a Lua script for `tools/probe.py`): `greet` (a library made with
the QOS toolchain, `tools/pkg_test/`), `hello` (a program needing
`libgreet.so`) and `evil` (its manifest changed after signing):

- `pkg update`: `greet` and `hello` new, through two pages;
  `evil: refused: signature: changed after it was signed`;
- `pkg install hello`: `greet` as a dependency, then `hello`;
  `etc/libpaths` gained `data/pkg/greet/lib`; `/data/pkg/hello/bin/hello
  world` printed `hello, world, from libgreet.so`; `sh -c hello` and a
  script `hello from-launcher two` through the launcher;
- `verify` intact, `files` and `owner` right, `remove greet`: `needed by hello`;
- a newer `hello` (one more file) published: `update`, `list` (can be
  had), `upgrade`, `verify`;
- that version disabled, the mock in the server's style: `update` says
  withdrawn (pages counted, `url`); `install hello` takes the older one
  (this round used the earlier scheme's versions; the host tests cover
  the semver ones);
- `remove hello` names `greet` as no longer needed, `autoremove` removes
  it, `etc/libpaths` as before, `data/pkg` empty;
- `greet`'s archive changed on the mock: `install hello` refused it
  (`checksum: SHA-256 ..., not the expected ...`), nothing on the data
  partition; `libgreet.so` overwritten on the disk: `verify` says CHANGED.

**End to end against the hosted service** (a test tenant the user made;
the keys are kept outside the repository, `Output/ports/pkg/`, the
customer key only in that test disk's `etc/bindist.conf`, with
`product-prefix qos-test2-`): `greet` and `hello` published with
`pkg_publish.py` as the products `qos-test2-greet` and `qos-test2-hello`,
version `1.0.0` (upstream 1.0.0, revision 0), three files per version
(reserved uploads), enabled; `evil` (`qos-test2-evil`) with its manifest
changed after signing. On QOS over HTTPS (the CA bundle above):

- `pkg update`: `greet 1.0.0` and `hello 1.0.0` new (the account's older
  `qos-test-*` products don't have the prefix and are left out);
  `evil 1.0.0: refused: signature: changed after it was signed`;
- `pkg install hello`: `greet 1.0.0 (a dependency)`, `hello 1.0.0`;
  `/data/pkg/hello/bin/hello semver` printed `hello, semver, from
  libgreet.so`, `sh -c hello` too; `remove greet`: `needed by hello`;
- a rebuild published (`--revision 1`: `1.0.1`, one more file): `update`
  new, `list` shows `1.0.1 can be had`, `info` `upstream 1.0.0, revision
  1`, `upgrade` replaced 1.0.0, `verify` intact;
- `remove hello`, `autoremove` removed `greet`, `data/pkg` empty.

An earlier round, with release and arch in the version
(`1.0-2_qos-1_x86_64`, products `qos-test-*`, the scheme before this one),
passed the same steps.

What is on that tenant (kept, as the user asked; all visible to its
customer `PublicTest`):

- `qos-test2-greet`, `qos-test2-hello` and `qos-test2-evil` `1.0.2`
  (revision 2): manifest format 2, with a `pkginfo.json` (description,
  category `libs` or `test`), `hello` and `evil` needing
  `libgreet.so >= 1.0.2`, `evil`'s manifest changed after signing
  (`Output/ports/pkg/publish_v2.sh`);
- ports, as built (`Output/x86_64/NAME.prt`), with their licences in
  `share/doc/NAME` and a `pkginfo.json` (`Output/ports/pkg/ports-stage`,
  `publish_ports.sh NAME UPSTREAM`): `qos-test2-lua` `5.5.100`,
  `qos-test2-make` `4.4.100` (GPL: the source's URL and QOS's patch in
  `share/doc/make`), `qos-test2-pcre2grep` `10.49.0`,
  `qos-test2-bsdtar` `3.8.1100` (the command `tar`). Not yet: `elinks`
  (upstream `0.20.1.1`, four parts, which the version scheme doesn't
  take), `file` and `nginx` (built with fixed paths on the data
  partition, `/data/share/magic.mgc` and `/data/web`, outside
  `data/pkg/NAME`);
- `qos-test2-greet` `1.0.0`, `qos-test2-hello` `1.0.0` and `1.0.1`,
  `qos-test2-evil` `1.0.0` (the tampered manifest): manifest format 1,
  which `pkg` now refuses;
- `qos-test-greet` (`1.0-1_qos-1_x86_64`: disabled, the archive only, the
  first try; `1.0-2_qos-1_x86_64`: three files), `qos-test-hello`
  (`1.0-1_qos-1_x86_64`), `qos-test-evil` (`1.0-1_qos-1_x86_64`): the old
  scheme;
- an upload URL asked for `qos-test-greet` `1.0.0.2` (to see whether the
  service takes four parts; never stored or completed).

## What is missing (draft)

- The settings file and a CA bundle in the image, with a release's key.
- A system update whose old and new parts can't run together ("QKernel and
  the modules"): the set held back and put in place at the restart.
- A `ports.sh` step that makes packages; an index of all packages (each
  `update` asks for every package's versions: a request per package).
- Interrupted installs: a cut between putting files in place and writing
  the record leaves files without a record (no journal yet).
- Conflicts and obsoletes in the manifest; holding packages back; downgrades.
- An ABI tag beyond release and arch (a module export whose parameters
  change gets a new mangled name: the `export:` needs catch that per
  package, at install time).
- SQLite for the cache (planned).
