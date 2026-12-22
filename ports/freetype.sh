# FreeType (https://freetype.org): fonts drawn into pixels (TrueType,
# OpenType, Type 1, ...), for NetSurf. Static libfreetype.a with its headers
# in include/freetype2 (find_package(Freetype), -lfreetype). With zlib
# (WOFF fonts; ports/zlib.sh) and Brotli (WOFF2: ports/brotli.sh, static:
# link -lbrotlidec -lbrotlicommon too), for web fonts; no bzip2, PNG or
# HarfBuzz: no colour emoji, no shaping.
# UNIX=ON: its Unix file access, a font mapped whole (libposix's mmap reads
# the file at once) instead of stdio's many small reads and seeks, which
# took seconds per font from the data partition.
PORT_VERSION=2.14.3
PORT_URL=https://download.savannah.gnu.org/releases/freetype/freetype-2.14.3.tar.xz
PORT_SHA256=36bc4f1cc413335368ee656c42afca65c5a3987e8768cc28cf11ba775e785a5f
PORT_SOURCE=freetype-2.14.3
PORT_OPTIONS="-DUNIX=ON -DBUILD_SHARED_LIBS=OFF -DFT_DISABLE_ZLIB=OFF -DFT_REQUIRE_ZLIB=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON
	-DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=OFF -DFT_REQUIRE_BROTLI=ON"
PORT_LIBRARIES=""
