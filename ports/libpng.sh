# libpng (http://www.libpng.org/pub/png/libpng.html): PNG pictures, for
# NetSurf. Static libpng16.a with <png.h> (find_package(PNG), -lpng16;
# link z too): libpng16.so is longer than 12 characters. Needs the zlib
# port first. UNIX=ON: libpng names its files as on Unix (QOS is no system
# its CMake knows), else liblibpng16_static.a. No tools, no tests, no assembly (the filters in C).
PORT_VERSION=1.6.59
PORT_URL=https://download.sourceforge.net/libpng/libpng-1.6.59.tar.xz
PORT_SHA256=d80dd2a38a37f803cb9b6ac7b14bd6e74ddc3b654780a8380bdf93523fdb4389
PORT_SOURCE=libpng-1.6.59
PORT_OPTIONS="-DUNIX=ON -DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_TESTS=OFF -DPNG_TOOLS=OFF -DPNG_HARDWARE_OPTIMIZATIONS=OFF"
PORT_LIBRARIES=""
