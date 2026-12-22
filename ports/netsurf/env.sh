# Building NetSurf for QOS (64-bit, E-350): what every step uses
QOS_ROOT=${QOS_ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)}
N=$QOS_ROOT/Output/ports/netsurf
S=$N/src
P=$N/prefix
TC=$QOS_ROOT/Output/x86_64-e350/toolchain/bin
export CC=$TC/x86_64-qos-gcc CXX=$TC/x86_64-qos-g++ AR=ar
export BUILD_CC=/opt/compiler-explorer/gcc-16.2.0/bin/gcc HOST_CC=$BUILD_CC
export PKG_CONFIG_PATH=$P/lib/pkgconfig PKG_CONFIG_LIBDIR=$P/lib/pkgconfig:$QOS_ROOT/Output/x86_64-e350/picolibc/usr/lib/pkgconfig
export PATH=$P/bin:$N/host/bin:$PATH
# -O3: CCOPT for the libraries (the buildsystem's -O2 comes after CFLAGS),
# CFLAGS for NetSurf (its framebuffer frontend adds -O2 before them)
NSMAKE="make -j12 PREFIX=$P NSSHARED=$P/share/netsurf-buildsystem GBFLAGS=-D GBFLAGS+=-g CCOPT=-O3 CXXOPT=-O3"
export CFLAGS="-I$N/prefix/include/quickjs -Wno-error=calloc-transposed-args -Wno-error=unterminated-string-initialization -Wno-error=discarded-qualifiers -Wno-error=incompatible-pointer-types -Wno-error=maybe-uninitialized -O3"
# C++ (our native files): no exceptions or RTTI, the shim leaves C++ frames
# with longjmp as Duktape's errors do
export CXXFLAGS="-I$N/prefix/include/quickjs -I$QOS_ROOT/Src/user/libraries/syslog/include -std=c++26 -fno-exceptions -fno-rtti -O3"
NS_OPTIONS="TARGET=framebuffer NETSURF_FB_FRONTEND=qos NETSURF_USE_JPEG=YES NETSURF_USE_PNG=YES NETSURF_USE_DUKTAPE=YES NETSURF_USE_NSSVG=YES NETSURF_USE_ROSPRITE=NO NETSURF_USE_WEBP=NO NETSURF_USE_JPEGXL=NO NETSURF_USE_NSLOG=NO NETSURF_USE_LIBICONV_PLUG=NO NETSURF_FB_FONTLIB=freetype NETSURF_FB_FONTPATH=/data/share/fonts/dejavu NETSURF_FRAMEBUFFER_RESOURCES=/data/share/netsurf"
export LDFLAGS="-fno-lto -L$P/lib -Wl,-u,qos_rtns $N/obj/qos_screen.o -ldisplay -lchannels -lquickjs -lplutovg -Wl,--start-group -lfreetype -lbrotlidec -lbrotlicommon -Wl,--end-group -L$QOS_ROOT/Output/x86_64-e350/libraries -lsyslog -lstdc++ -lpthread"
