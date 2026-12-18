# ELinks (https://github.com/rkd77/elinks, GPLv2): a text web browser,
# data/bin/elinks. Its own terminal code (no curses), HTTP, HTTPS, FTP,
# file:, cookies, history, bookmarks, CSS (its own, not libcss). Build the
# ports zlib, openssl and libstdcxx first (one file of ELinks is C++:
# std::map). Built with Meson (picolibc's, MESON=), with QOS's compilers.
#
# Off: what needs a library QOS has no port of (IDN, TRE, libcss, gpm,
# expat for XBEL, bzip2, brotli, zstd, lzma, gettext), what runs other
# programs through fork and pipes (mailcap, CGI; QOS's fork is a copy whose
# pipes don't lead back), IPv6, SFTP and the mouse (xterm reports, which
# channels doesn't send).
#
# ports/elinks/qos.patch:
#   - names are looked up in the program itself (NO_ASYNC_LOOKUP): ELinks
#     would look them up in a copy made by fork, answering through a pipe;
#   - TLS over a descriptor BIO: QOS's OpenSSL is built without sockets
#     (no-sock), so SSL_set_fd isn't there; BIO_new_fd reads and writes the
#     socket with read and write;
#   - certificates are checked (as ELinks does by default) against
#     /etc/cacert.pem, where the curl port looks too: OpenSSL's own place,
#     /etc/ssl/, can't be made in QOS's root (directories don't nest).
#     Not on the image: put a CA bundle there (qosfs put, probe.py --put);
#     without one, HTTPS says "SSL error" unless
#     -eval 'set connection.ssl.cert_verify = 0';
#   - its directory (history, cookies, bookmarks, elinks.conf) is
#     /data/elinks, not $HOME/.config/elinks: $HOME is QOS's root.
#     ELINKS_CONFDIR or -config-dir choose another; without a data
#     partition it runs without one, as with -no-home;
#   - no ifaddrs (only 127.x counts as local), no pixel size in struct
#     winsize, no utime (QOS keeps no times).
#
# The master instance (other ELinks started meanwhile attach to it over a
# Unix socket) isn't there: each one runs by itself, as with -no-connect.
PORT_VERSION=0.20.1.1
PORT_URL=https://github.com/rkd77/elinks/releases/download/v0.20.1.1/elinks-0.20.1.1.tar.xz
PORT_SHA256=ea41cf073277ca2870e1f078a28dded7d45b52f67833dc38b4fef134e3f64860
PORT_SOURCE=elinks-0.20.1.1
PORT_PROGRAMS="elinks:data/bin/elinks"

port_build_custom() {
	# the patch once (the sources stay unpacked between builds)
	if ! grep -q '__QOS__' "$PORT_SOURCE_DIR/src/config/home.c"; then
		patch -d "$PORT_SOURCE_DIR" -p1 < "$QOS_ROOT/ports/elinks/qos.patch" || return 1
	fi
	if [ -z "$MESON" ]; then
		if command -v meson > /dev/null; then
			MESON=meson
		else
			MESON="uvx meson"
		fi
	fi
	cat > cross.txt <<CROSS || return 1
[binaries]
c = '$QOS_ROOT/Output/toolchain/bin/i686-qos-gcc'
cpp = '$QOS_ROOT/Output/toolchain/bin/i686-qos-g++'
ar = 'ar'
strip = 'strip'
pkg-config = 'false'

[host_machine]
system = 'qos'
cpu_family = 'x86'
cpu = 'i686'
endian = 'little'

[properties]
needs_exe_wrapper = true

[built-in options]
cpp_link_args = ['-lstdc++']
CROSS
	options="-Dlibcss=false -Didn=false -Dtre=false -Dgpm=false -Dnls=false -Dgettext=false
		-Dxbel=false -Dbzlib=false -Dbrotli=false -Dzstd=false -Dlzma=false -Dlibcurl=false
		-Dsftp=false -Dbittorrent=false -Dfinger=false -Dgopher=false -Dmailcap=false -Dipv6=false
		-Dmouse=false -Dbacktrace=false -Dtest-js=false
		-Ddoc=false -Dapidoc=false -Dhtmldoc=false -Dpdfdoc=false
		-Dopenssl=true -Dzlib=true -Doptimization=s -Ddebug=false"
	wipe=""
	[ -d meson/meson-private ] && wipe=--wipe	# configured before: anew
	# shellcheck disable=SC2086
	$MESON setup $wipe meson "$PORT_SOURCE_DIR" --cross-file cross.txt $options \
		&& $MESON compile -C meson
}
