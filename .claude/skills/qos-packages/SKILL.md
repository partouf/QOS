---
name: qos-packages
description: Sign QOS files (modules, programs, libraries, QKernel, programs that need a JIT) and make, test and publish QOS packages (tools/qossign, tools/pkg_publish.py, sbin/pkg, sbin/update). Use before signing anything by hand, staging or publishing a package, releasing a new version of one, or getting a new QKernel onto a running machine.
---

# Packaging and signing

Background: `Docs/Signing.md` (what is checked where, keys, the updater) and `Docs/Packages.md` (manifest, versions, system files, publishing, tests). Both begin with choices the user made: don't change those without asking.

## Rules

- **Publish only when the user asks for it.** A published version is out of your hands: test it first, and give changed content a new revision, never the same version again.
- **Never show or commit a key:** not `~/.config/qos/signing/*`, not the BinDist admin key (`Output/ports/pkg/keys.env`; the read-only key in `Src/bindist.conf` is public). Pass them in the environment (`BINDIST_ADMIN_KEY`) and don't print the files.
- **The release key is the user's.** It asks for a passphrase: let the user run `tools/sign_release.sh IMAGE` or `qossign sign` with it, and never make a new release key yourself.
- **Allow a JIT (`--allow-jit`) only for a program the user decided on.** It lets a program have memory writable and executable at once, and `bin/linux` hands it on only to programs signed for it.
- Don't replace files or restart on a machine the user is using unless they asked for it. Test on a QEMU of your own.

## Signing

The build signs every module, program and library it stores with the development key, so usually there is nothing to do. By hand (the ports' programs that run with clearances 0 to 2, Linux programs with a JIT, QKernel for `update`):

```sh
Q=Output/qossign/qossign; K=~/.config/qos/signing/development.key
$Q sign $K FILE...                 # in place; a signature there is replaced, what it allowed is kept
$Q sign --allow-jit $K FILE
$Q check Output/x86_64/trusted_keys.prt FILE...   # as QKernel checks; says what it allows
```

- **Sign last:** any change afterwards (`strip`, `patchelf`, a copy from an unsigned original) spoils the signature. Check the staged file, not the one you built.
- **A program signed for a JIT loads only signed libraries**, its loader included: sign those too (`ports/linux-runtime/build.sh`).
- Signing changes the file, so a manifest made before no longer fits: sign, then package.
- The development key counts only where `etc/trusted_keys` lists it: a release image refuses what it signed, packages too.

## A package

1. **Which packages changed?** Only those whose files did (compare the staged files with the fresh build). QKernel and the modules are the package `qos-system` (below), the programs of `sbin/` `qos-sbin`, `sbin/pkg` and `sbin/update` the package `pkg`, which it needs: publish that first.
2. **Build** the part (`QOS_64=1 ./build.sh NAME`, `QOS_64=1 ./ports.sh NAME`) and test that build (skill `qos-test`).
3. **Stage** the files in `Output/ports/pkg/ports-stage/NAME/` as they go into `data/pkg/NAME/` (`bin/`, `lib/`, `share/`). System files go under `system/` with their path from the root (`system/bin/linux`). `pkginfo.json` has the summary, description, category, and the needs its ELF files don't show: a Linux program's packages have to be named there. Where there is a script, use it: `ports/NAME.sh` with `PORT_PACKAGE`, `ports/linux-runtime/build.sh`, `tools/pkg_stage_bin.sh`, `tools/pkg_stage_system.sh`, `tools/pkg_stage_sbin.sh`, `tools/pkg_stage_pkg.sh` (all with `QOS_64=1`, or they stage 32-bit files). Otherwise copy: `cp Output/x86_64/linux.prt .../linux/system/bin/linux`.
4. **Version:** `NAME UPSTREAM --revision N` makes MAJOR.MINOR.(PATCH * 100 + N): `linux 0.1 --revision 11` is 0.1.11, `nodejs 26.15.1 --revision 1` is 26.15.101. Same upstream: one revision higher than the newest published. The archives in `Output/ports/pkg/ports/NAME/` show what was made here, `pkg list` what is published.
5. **Pack without uploading** (no `--api`) and look at `manifest.json`: the version, the files, and which needs came or went since the version before:
   ```sh
   python3 -I tools/pkg_publish.py NAME UPSTREAM Output/ports/pkg/ports-stage/NAME --revision N \
       --packages Output/ports/pkg/ports --out Output/ports/pkg/ports/NAME
   ```
   If it needs a newer package, set `at_least` in `pkginfo.json`. A new QKernel can't be expressed as a need, unless it is for a new export: say so in the description and to the user.
6. **Test with the mock** when dependencies, system files or the tools changed: `tools/bindist_mock.py --store DIR --port PORT --style server` and `--api http://127.0.0.1:PORT/v1` with the mock's admin key (QEMU reaches it at `10.0.2.2`). `Docs/Packages.md`, "Testing", has the cases.
7. **Publish**, what others need first and what needs it last. `sh Output/ports/pkg/publish_ports.sh NAME UPSTREAM REVISION` does it for the test tenant, where that script exists (it isn't in the repository: it holds the account's settings); else `pkg_publish.py` with `--api`, `--product-prefix` and `--customer`. The last line must say `enabled NAME VERSION`.
8. **Install it from the server** on a QEMU of your own that starts with the old version, then `pkg verify NAME` and the test that failed before. What that takes:
   - `etc/bindist.conf` on the QOS volume, and the CA certificates at `data/etc/ssl/cert.pem` (`pkg` says "Problem with the SSL CA cert" without them);
   - for system files, `pkg` with clearances 0 to 3: `sudo pkg`, or without a passphrase through `probed` (port 7070, forward it): `tools/probe.py HOST:PORT -e "qos.run('sbin/pkg', {'install', 'NAME'}, {sharing='allowed', out='data/tmp/p.txt', err='data/tmp/p.txt'})"`, then read that file. An SSH session's clearance is too low.
9. **Tell the user** the version, what is in it, what was tested, and what a machine needs besides (a new QKernel first, a restart).

A new port or package that stays: its recipe goes into `ports/`, and it is documented in `Docs/Build.md` ("Ports") or `Docs/Packages.md`.

## QKernel and modules on a running machine

The package `qos-system` (`QOS_64=1 tools/pkg_stage_system.sh`: QKernel, `mods/`) brings them, used from the next restart. It suits changes where old and new parts can run together until then; so an export that changes gets its new form beside the old one, which stays, deprecated (`Docs/Packages.md`, "QKernel and the modules"). `probe`, `probed` and `nettermd` never go into it.

One file alone goes through `sbin/update`, which checks the file's own signature. The build doesn't sign QKernel, so sign a copy:

```sh
cp Output/x86_64/qkernel.prt qk.upd && $Q sign $K qk.upd
# on the machine: update /data/qk.upd QKernel   (or: update FILE mods/NAME), then sudo reboot
```

There is no fallback: a QKernel that doesn't boot needs the install CD. Boot that very build in QEMU first. When `bin/linux` or a module depends on a kernel change, install QKernel first, restart, then the rest.
