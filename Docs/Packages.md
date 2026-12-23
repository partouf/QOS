# Packages

QOS's packages: published on BinDist (https://docs.bindist.eu), fetched and
installed on QOS by `pkg`, a draft. The research behind the choice of
BinDist ("option E") is in `Output/ports/pkgresearch/REPORT.md` (not
committed).

Code: `Src/user/libraries/bindist/` (the API client, `libbindist.a`),
`Src/user/pkg/` (the package manager, `data/bin/pkg`), `ports/libsolv.sh`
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
  - `manifest.json`: name, version, release, arch, summary, what it
    provides and needs, its commands, the archive's size and SHA-256,
    every file with size, SHA-256 and executable mark;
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
- **`pkg` is in `data/bin`** (`DATA_PROGRAMS`), not `bin/` (its last free
  place stays free): packages live on the data partition anyway, so a QOS
  without one has nothing for `pkg` to do. It runs in group 4, no
  privilege: everything it writes is on the data partition, except
  `etc/libpaths` (group 4 on the image).
- **The settings file** is `data/etc/bindist.conf` if there is one (a
  test, a mirror), else `etc/bindist.conf`, or `--config FILE`. It is not
  in the image's `DATA_FILES` yet: the key of a release is to be made.

      url      https://api.bindist.eu/v1   the API's base, with /v1
      key      TENANT.SECRET                the read-only customer key (never printed)
      release  qos-1                        which builds are this system's
      arch     x86_64
      product-prefix  x86-64-               optional: when one account holds several archs
      product-suffix  -e350                 optional, likewise
      channel  Test                         optional: X-Channel, disabled versions too
      ca       /data/etc/ssl/cert.pem       optional: the CA bundle for HTTPS

## HTTPS: the CA bundle

Neither `etc/cacert.pem` (curl's built-in path `/etc/cacert.pem`,
`ports/curl.sh`) nor `/etc/ssl/cert.pem` (OpenSSL's, which ELinks reaches
through the link `etc/ssl` -> `data/etc/ssl`, `Docs/TextBrowser.md`) is on
the image. `libbindist` uses curl's default unless the settings name `ca`.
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

## The package manager: pkg

    pkg [--config FILE] update | list [TEXT] | search TEXT | info NAME | install NAME...
        | remove NAME... | autoremove | upgrade [NAME...] | verify [NAME...] | files NAME | owner PATH

- **update:** the applications tagged with the release and arch (every
  page) whose ids have the settings' product prefix and suffix (the rest
  is the package's name), per package its versions (one that isn't
  `MAJOR.MINOR.PATCH` is reported and left out); for a version not seen before, its
  file list, `manifest.json` and `manifest.sig` (fetched into memory,
  their sizes and BinDist's SHA-256 checked), the signature checked, the
  manifest's name, version, release and arch compared with what BinDist
  says; kept in the cache. A version that is gone, inactive or disabled
  is marked withdrawn; a package no longer listed gets all its versions
  withdrawn. A refused manifest is reported and left out.
- **list / search / info:** from the cache; `info` lists every version
  with its needs, provides and commands, and what is installed.
- **install:** resolved (libsolv) from the cache: the newest versions
  whose needs are met, dependencies first; then per package, one at a
  time: the archive fetched into `/tmp`, checked, unpacked, the launchers
  and `etc/libpaths` line made, the record written. A package installed
  as a dependency and now asked for by name becomes explicit.
- **remove:** refused while an installed package needs it ("needed by");
  says which dependencies are no longer needed. **autoremove** removes
  those (dependencies nothing installed by name needs).
- **upgrade:** every installed package (or those named) to its newest
  version, with what that needs; files of the old version that the new
  one hasn't are removed.
- **verify:** every installed file against the record's size, SHA-256
  and executable mark, and the launchers.
- **files / owner:** an installed package's files; which package a path is of.

### Signatures

`manifest.sig` is what `tools/qossign sign` appends to a file, without the
file: the block table and trailer (`qos/signed_file.h`, Monocypher's
BLAKE2b EdDSA, `Docs/Signing.md`). `pkg` checks it as `sbin/update` does
(`Src/cpp/signing/signed_file.cpp` and Monocypher compiled in): against
`etc/trusted_keys` (only while it is of group 0), release keys always,
development keys only when the key file lists one, so a release image
refuses packages signed with the development key. Manifests are checked
again whenever the cache is read. The manifest is the root of trust: it
holds the archive's SHA-256 and every file's; BinDist's checksum is
compared too, but trusted for nothing.

There are no keys for packages alone: the protection is a key file only
group 0 can write, so a second key file for packages would have to be on
the QOS volume as well (a decision).

### Installing: where things go

    data/pkg/NAME/...                 the package's files, as in its archive
    data/bin/COMMAND                  a launcher for each command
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
| a launcher script in `data/bin` (**built**) | `#!/bin/sh`, `# pkg: NAME`, `/data/pkg/NAME/bin/CMD $@`: `sh` runs it by name; the program runs from its own directory, so its `../lib` is found | one `sh` per run; `$@` splits arguments again (quoting is lost); only where nothing else is (another file there is left, with a warning) |
| a link in `etc/links.conf` | `fs` follows it | QKernel searches libraries from the link's directory (`data/bin`), not the package's; `sh` runs only `REGULAR` files (`fs::status` reports `LINK`); the file is everyone's |
| the program copied to `data/bin` | no `sh` | twice the space; its `../lib` is `data/lib` |
| `data/pkg/*/bin` in `$PATH` | nothing written | a change in `userenv` (the initial `PATH`), a directory per package to search |

**Libraries of one package for another's programs:** a package with a
`lib/` gets the line `data/pkg/NAME/lib` in `etc/libpaths` (taken out on
remove), written in place (the QOS volume's `etc/` has no room for a
second file). Other ways: copy the libraries into `data/lib` (already
listed; space twice, name conflicts) or a second, data-partition list of
directories for QKernel (a kernel change).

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
provide `NAME = VERSION`, its provides (`so:libgreet.so`) and its needs as
requires (`so:libz.so`, `module:fs`, `export:_ZN2fs4readE...`,
`package:NAME` as the bare name). The running system is one more installed
solvable, `qos-system`, locked, providing the modules, the exports
programs of `pkg`'s group may call (QKernel's module `modules`, what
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

## Publishing: tools/pkg_publish.py

    python3 -I tools/pkg_publish.py NAME UPSTREAM_VERSION STAGED_DIR [--revision N] [--summary TEXT]
        [--release qos-1] [--arch x86_64] [--needs NEED...] [--command bin/X...] [--signing-key KEY]
        [--out DIR] [--api URL --admin-key KEY] [--customer ID...] [--product-prefix P] [--product-suffix S]
        [--upload reserved|multipart] [--keep-disabled]

The version is computed from the upstream version and `--revision` (the
scheme above). From a staged tree it makes the archive (pax, sorted, owner
0, times 0: the same bytes each time), the manifest and its signature
(`qossign sign` on a copy, the appended part kept), into
`Output/packages/NAME-VERSION`. Provides and needs come from the ELF files
(`readelf`): a library in `lib/` provides `so:SONAME`; a `DT_NEEDED` with
`.so` the package doesn't provide is `so:NAME`; one without `.so` is a
module (`module:NAME`), and each undefined symbol that module's import
library (`Output/x86_64/libNAME.so`) defines is `export:SYMBOL`. Commands:
the executables in `bin/`. With `--api` it creates the application (the
product `PREFIX` + `NAME` + `SUFFIX`; tags `qos-pkg`, release, arch;
`--customer` for the customers whose keys may see it; an existing
application is fine), uploads the three files (`reserved`: the large-file
flow above, what the hosted service needs; `multipart`: the documented
form), and enables the version. The admin key comes from `--admin-key` or
`BINDIST_ADMIN_KEY` (`TENANT.SECRET`).

Missing: a `ports.sh` step that stages a port's files and calls it; TOTP
for enabling, when an account has it; README.md.

## Testing

**Host tests** (`tools/tests/run.sh bindist pkg`): `bindist` (51 checks)
reads the documentation's examples and the server source's answers
(applications with cursor and page pagination, versions with and without
checksums, files in order, both download link shapes, share links, error
envelopes, broken JSON) and the settings file; `pkg` (75 checks): the
manifest (and what it refuses: `..`, absolute paths, capitals, unknown
needs, files twice, format 2, a version that isn't `MAJOR.MINOR.PATCH`),
version order (revisions in the patch number), product names with a
prefix or suffix, the tar reader on archives made in the test (ustar
prefix, pax path, fed in pieces of 1, 7, 512 and 100000 bytes; a link, a
bad checksum, a cut archive refused), the records, and the resolver on
libsolv (a version passed over for a missing module, a withdrawn one, a
cycle, upgrade, dependents, orphans). It builds libsolv for the build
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

- `qos-test2-greet` `1.0.0`, `qos-test2-hello` `1.0.0` and `1.0.1`,
  `qos-test2-evil` `1.0.0` (the tampered manifest): the current scheme;
- `qos-test-greet` (`1.0-1_qos-1_x86_64`: disabled, the archive only, the
  first try; `1.0-2_qos-1_x86_64`: three files), `qos-test-hello`
  (`1.0-1_qos-1_x86_64`), `qos-test-evil` (`1.0-1_qos-1_x86_64`): the old
  scheme;
- an upload URL asked for `qos-test-greet` `1.0.0.2` (to see whether the
  service takes four parts; never stored or completed).

## What is missing (draft)

- The settings file and a CA bundle in the image, with a release's key.
- Privileged places (`sbin/`, `mods/`): `pkg` installs only into the data
  partition in group 4; privileged files would go through a daemon like
  `sbin/update` (group 1).
- A `ports.sh` step that makes packages; an index of all packages (each
  `update` asks for every package's versions: a request per package).
- Interrupted installs: a cut between putting files in place and writing
  the record leaves files without a record (no journal yet).
- Conflicts and obsoletes in the manifest; holding packages back; downgrades.
- An ABI tag beyond release and arch (a module export whose parameters
  change gets a new mangled name: the `export:` needs catch that per
  package, at install time).
- SQLite for the cache (planned).
