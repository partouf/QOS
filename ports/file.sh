# file (https://www.darwinsys.com/file/, BSD): says what kind of file a
# file is, by its contents. Build the port zlib first (it looks into gzip
# files with -z). Program data/bin/file and its database
# magic.mgc (10MB, so on the data partition, not on the QOS volume), which it
# finds by itself in the package's directory (data/pkg/file/share,
# Docs/Packages.md) or in data/share.
#
# The database is compiled by a file of the same version, so the recipe
# first builds one for this machine (cc), in Output/ports/build/file-host:
# Output/ports/build/file-host/src/file -m Output/ports/src/file-5.48/magic.mgc
# is that one, which knows QOS's programs too.
#
# It looks at the first 1MB of a file, not 7MB:
# reading that takes seconds on an IDE disk; -P bytes=N for more.
#
# ports/file/qos.patch: QOS's note (qos/abi/program_note.h) is shown, as
# those of other systems are: "for QOS, system calls 1".
PORT_VERSION=5.48
PORT_URL=https://astron.com/pub/file/file-5.48.tar.gz
PORT_SHA256=ed14656883b23a364b4057c05595d93252da9bc473d30106519519d0da141283
PORT_SOURCE=file-5.48
PORT_PROGRAMS="file:data/bin/file"
PORT_TEST_DATA="magic.mgc:data/share/magic.mgc"

port_build_custom() {
	# the patch once (the sources stay unpacked between builds)
	if ! grep -q '"QOS"' "$PORT_SOURCE_DIR/src/readelf.c"; then
		patch -d "$PORT_SOURCE_DIR" -p1 < "$QOS_ROOT/ports/file/qos.patch" || return 1
	fi
	options="--disable-shared --enable-static --disable-libseccomp --disable-bzlib --disable-xzlib
		--disable-zstdlib --disable-lzlib --disable-lrziplib"
	host="$QOS_ROOT/Output/ports/build/file-host"
	mkdir -p "$host" || return 1
	# shellcheck disable=SC2086
	( cd "$host" && "$PORT_SOURCE_DIR/configure" $options --disable-zlib && make -j"$JOBS" ) \
		&& cp "$host/magic/magic.mgc" "$PORT_SOURCE_DIR/magic.mgc" \
		&& "$PORT_SOURCE_DIR/configure" $options --enable-zlib --host="$QOS_ARCH-pc-elf" \
			CC="$QOS_CC" CFLAGS="-Os -DFILE_BYTES_MAX=1048576" \
		&& make -C src clean \
		&& make -C src -j"$JOBS" MAGIC=/data/pkg/file/share/magic:/data/share/magic
}
