# nginx (https://nginx.org, BSD): an HTTP server, with PCRE2 (rewrite,
# regular expression locations), zlib (gzip) and OpenSSL (https): build
# the ports pcre2, zlib and openssl first. Program data/test/nginx (bin/ is
# full), its prefix /data/test/web on the data partition: conf/nginx.conf
# (ports/nginx/nginx.conf), conf/mime.types, html/index.html
# (PORT_TEST_DATA). Started as data/test/nginx; serves port 8080 (QEMU:
# ./run.sh ... -nic user,model=e1000,hostfwd=tcp:127.0.0.1:18080-:8080,
# then http://127.0.0.1:18080/).
#
# As QOS runs it: one process (master_process off: no fork), daemon off,
# poll; user root (QOS has no users); the error log on standard error, the
# PID file and access log in the prefix (no logs/ needed).
#
# Its configure runs test programs; one built for QOS can't run here (its
# system calls are QOS's numbers: on Linux, GROW_HEAP is fork).
# ports/nginx/qos.patch:
#   - --crossbuild=PLATFORM runs none: a test that links is found (a "bug"
#     taken to be absent), a value is not known (that feature not found),
#     a type's size is read with nm from an object (char x[sizeof(T)]), the
#     byte order is little endian (NGX_ENDIANNESS=big for the other)
#   - OpenSSL without its socket code (the openssl port: OPENSSL_NO_SOCK):
#     the connection's socket as a file-descriptor BIO, not SSL_set_fd
#   - cpuid on i386 without its own assembly (QOS's compiler defaults to
#     -masm=intel; QOS programs aren't position-independent, so %ebx is free)
# The platform is QOS:1:i686 (the generic Unix one), with _GNU_SOURCE (as
# nginx sets for Linux: MAP_ANON, accept4, ...).
PORT_VERSION=1.30.9
PORT_URL=https://nginx.org/download/nginx-1.30.9.tar.gz
PORT_SHA256=ac9d2bdee6da1f98e12eedf25775048dab2ca2253a4979f54f0402eaaf414039
PORT_SOURCE=nginx-1.30.9
PORT_PROGRAMS="nginx:test/nginx"
PORT_TEST_DATA="ports/nginx/nginx.conf:test/web/conf/nginx.conf conf/mime.types:test/web/conf/mime.types ports/nginx/index.html:test/web/html/index.html"

port_build_custom() {
	# the patch once (the sources stay unpacked between builds)
	if ! grep -q NGX_CROSSBUILD "$PORT_SOURCE_DIR/auto/options"; then
		patch -d "$PORT_SOURCE_DIR" -p1 < "$QOS_ROOT/ports/nginx/qos.patch" || return 1
	fi
	prefix=/data/test/web
	( cd "$PORT_SOURCE_DIR" && ./configure --crossbuild=QOS:1:i686 --with-cc="$QOS_ROOT/Output/toolchain/bin/i686-qos-gcc" --with-cc-opt=-D_GNU_SOURCE \
		--prefix=$prefix --sbin-path=$prefix/nginx --pid-path=$prefix/nginx.pid --error-log-path=stderr \
		--http-log-path=$prefix/access.log --with-poll_module --with-select_module \
		--with-http_ssl_module --with-pcre --with-ld-opt="-lnetsockets -lrandomness" \
		--builddir="$PORT_BUILD_DIR" && make -j"$JOBS" )
}
