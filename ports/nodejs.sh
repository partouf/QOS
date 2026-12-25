# Node.js (https://nodejs.org) with npm, for bin/linux: the official build
# for Linux on x86-64 (not compiled here), staged as the package nodejs with
# its executable signed for V8's JIT (Docs/Signing.md, "The permission for a
# JIT compiler"). Such a program loads only signed libraries: it needs the
# packages of ports/linux-runtime/build.sh. 64-bit only:
#   QOS_64=1 ./ports.sh nodejs
# makes Output/ports/pkg/ports-stage/nodejs (PKG_STAGE=directory: in there
# instead), for tools/pkg_publish.py (Docs/Packages.md) with
#   nodejs 26.15.1 DIRECTORY --revision 1
#
# Left out: the headers for native add-ons (include/). bin/npm and bin/npx
# are links in the archive, which a package can't hold: small scripts
# instead (ports/nodejs/). The SHA-256 is nodejs.org's (SHASUMS256.txt).
PORT_VERSION=26.15.1
PORT_URL=https://nodejs.org/dist/v26.15.1/node-v26.15.1-linux-x64.tar.xz
PORT_SHA256=382e7f8a496c242fcfa2063d23d7904cb5b0629a6cb059e26548f047511e41ae
PORT_SOURCE=node-v26.15.1-linux-x64
PORT_PACKAGE=nodejs

port_build_custom() {
	[ "$QOS_ARCH" = x86_64 ] || { echo "nodejs: 64-bit only (QOS_64=1)"; return 1; }
	cd "$QOS_ROOT" || return 1
	recipe=ports/nodejs
	stage=${PKG_STAGE:-Output/ports/pkg/ports-stage}/nodejs
	# in place of what was staged before, once it is complete
	new=$PORT_BUILD_DIR/stage
	rm -rf "$PORT_BUILD_DIR/stage"
	mkdir -p "$new/bin" "$new/share/doc/nodejs" "$(dirname "$stage")" || return 1
	cp "$PORT_SOURCE_DIR/bin/node" "$recipe/npm" "$recipe/npx" "$new/bin/" || return 1
	chmod +x "$new/bin/npm" "$new/bin/npx"
	cp -R "$PORT_SOURCE_DIR/lib" "$new/" && cp -R "$PORT_SOURCE_DIR/share" "$new/" || return 1
	cp "$PORT_SOURCE_DIR/LICENSE" "$PORT_SOURCE_DIR/README.md" "$PORT_SOURCE_DIR/CHANGELOG.md" "$new/share/doc/nodejs/" || return 1
	cp "$recipe/npmrc" "$new/lib/node_modules/npm/npmrc" && cp "$recipe/pkginfo.json" "$new/" || return 1
	has_signing
	"$QOSSIGN" sign --allow-jit "$DEVELOPMENT_KEY" "$new/bin/node" || return 1
	rm -rf "${stage:?}" && mv "$new" "$stage"
}
