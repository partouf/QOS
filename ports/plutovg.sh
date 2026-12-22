# PlutoVG (https://github.com/sammycage/plutovg): 2D vector graphics in C,
# anti-aliased paths (fill rules, strokes with joins and caps, dashes,
# transforms) and gradients into a pixel buffer, as a static library in
# the sysroot (-lplutovg, <plutovg/plutovg.h>): NetSurf's framebuffer
# frontend draws paths (SVG) with it.
PORT_VERSION=1.3.3
PORT_URL=https://github.com/sammycage/plutovg/archive/v1.3.3/plutovg-1.3.3.tar.gz
PORT_SHA256=2b0d17a6e016f47b86f9c00e2cb82600041b1ea1f7d2a00c2d46ae542cbfed3c
PORT_SOURCE=plutovg-1.3.3
PORT_OPTIONS="-DBUILD_SHARED_LIBS=OFF -DPLUTOVG_BUILD_EXAMPLES=OFF -DPLUTOVG_DISABLE_FONT_FACE_CACHE_LOAD=ON"
PORT_TARGETS=""
PORT_LIBRARIES=""
