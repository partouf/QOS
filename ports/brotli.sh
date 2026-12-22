# Brotli (https://github.com/google/brotli): the compression of WOFF2 fonts
# (and of HTTP's "br"), as static libraries in the sysroot (-lbrotlidec,
# -lbrotlienc, -lbrotlicommon after them; <brotli/decode.h>, pkg-config
# libbrotlidec): FreeType decodes WOFF2 with it (ports/freetype.sh), for
# NetSurf's web fonts. The archive under its versioned name (GitHub's other
# form, the same bytes), not "v1.2.1.tar.gz", which other ports' tags share.
PORT_VERSION=1.2.1
PORT_URL=https://github.com/google/brotli/archive/v1.2.1/brotli-1.2.1.tar.gz
PORT_SHA256=98d35d11a78dc453aebb7d10c3748f3f73ff78c8267c0dc697b8631f67bf7e8f
PORT_SOURCE=brotli-1.2.1
PORT_OPTIONS="-DBUILD_SHARED_LIBS=OFF -DBROTLI_BUILD_TOOLS=OFF -DBROTLI_DISABLE_TESTS=ON -DBUILD_TESTING=OFF"
PORT_TARGETS=""
PORT_LIBRARIES=""
