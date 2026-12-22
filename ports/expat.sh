# expat (https://libexpat.github.io): an XML parser, as a static library
# in the sysroot (-lexpat, find_package(EXPAT), <expat.h>): libdom's XML
# binding, which NetSurf's SVG library libsvgtiny parses with.
# Its entropy for hash salts: getentropy (libposix, the module randomness);
# set to ON, as AUTO turns it off again in expat 2.11.0's CMakeLists.txt.
PORT_VERSION=2.11.0
PORT_URL=https://github.com/libexpat/libexpat/releases/download/R_2_11_0/expat-2.11.0.tar.xz
PORT_SHA256=61e7614b602201c28a189dafee78f5bceaee192bbde46a930752ff09cf5542fa
PORT_SOURCE=expat-2.11.0
PORT_OPTIONS="-DEXPAT_WITH_GETENTROPY=ON -DEXPAT_SHARED_LIBS=OFF -DEXPAT_BUILD_TOOLS=OFF -DEXPAT_BUILD_EXAMPLES=OFF -DEXPAT_BUILD_TESTS=OFF -DEXPAT_BUILD_DOCS=OFF -DEXPAT_BUILD_FUZZERS=OFF"
PORT_TARGETS=""
PORT_LIBRARIES=""
