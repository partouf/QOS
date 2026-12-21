# libjpeg-turbo (https://libjpeg-turbo.org): JPEG pictures, for NetSurf.
# Static libjpeg.a with <jpeglib.h> (find_package(JPEG), -ljpeg); not the
# TurboJPEG API. No SIMD (its assembly needs NASM's flags for QOS's
# objects: not tried yet), no tools or tests.
PORT_VERSION=3.2.2
PORT_URL=https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.2.2/libjpeg-turbo-3.2.2.tar.gz
PORT_SHA256=6d47c2b56790451c118a7a5d6a905c7a0f0ca51ba7adeaf5321f576d95ed385a
PORT_SOURCE=libjpeg-turbo-3.2.2
PORT_OPTIONS="-DENABLE_SHARED=OFF -DENABLE_STATIC=ON -DWITH_TURBOJPEG=OFF -DWITH_SIMD=OFF -DWITH_TOOLS=OFF -DWITH_TESTS=OFF"
PORT_LIBRARIES=""
