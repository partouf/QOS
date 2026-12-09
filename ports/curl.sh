# curl (https://curl.se): libcurl, transfers by URL, and the curl tool.
# libcurl as lib/libcurl.so, with TLS (the openssl port's lib/libssl.so and
# lib/libcrypto.so: build it first) and zlib (the zlib port's lib/libz.so;
# --compressed), IPv4, the blocking resolver (getaddrinfo:
# numbers and etc/hosts). Certificates are checked against
# /etc/cacert.pem (etc/cacert.pem, not on the image: put a CA bundle there,
# or use -k). Every protocol curl has is built; HTTP and HTTPS are the
# tested ones. On libposix's sockets
# (Docs/PosixSockets.md). No wakeup pair (CURL_DISABLE_SOCKETPAIR): QOS has
# no pipe or socketpair, and curl's fallback, a TCP connection over
# 127.0.0.1, needs a loopback device; only curl_multi_wakeup goes with it.
# --programs: the curl tool as bin/curl.
PORT_VERSION=8.23.0
PORT_URL=https://curl.se/download/curl-8.23.0.tar.gz
PORT_SHA256=e3de77cfa6367083c776a26647fc9f633b538c06c3baa73d931a252ac8f72b49
PORT_SOURCE=curl-8.23.0
PORT_OPTIONS="-DBUILD_SHARED_LIBS=ON -DBUILD_STATIC_LIBS=OFF -DBUILD_CURL_EXE=ON -DBUILD_TESTING=OFF
	-DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF -DBUILD_EXAMPLES=OFF
	-DCURL_ENABLE_SSL=ON -DCURL_USE_OPENSSL=ON -DCURL_ZLIB=ON -DCURL_CA_BUNDLE=/etc/cacert.pem -DCURL_CA_PATH=none -DCURL_BROTLI=OFF
	-DCURL_ZSTD=OFF -DUSE_NGHTTP2=OFF -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBSSH2=OFF -DUSE_LIBIDN2=OFF
	-DENABLE_IPV6=OFF -DENABLE_THREADED_RESOLVER=OFF -DENABLE_UNIX_SOCKETS=OFF -DCURL_USE_PKGCONFIG=OFF
	-DCURL_DISABLE_SOCKETPAIR=ON -DCMAKE_EXE_LINKER_FLAGS=-Wl,--no-as-needed,-lnetsockets,-lrandomness,--as-needed"
PORT_TARGETS="libcurl_shared curl"
PORT_LIBRARIES="libcurl.so"
PORT_PROGRAMS="curl:curl"
