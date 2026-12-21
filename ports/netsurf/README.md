# NetSurf for QOS

NetSurf 3.11 with its framebuffer frontend, as `data/bin/netsurf` (64-bit,
E-350), with JavaScript on QuickJS-ng 0.18 (`ports/quickjs`) instead of
Duktape. Not yet a `ports.sh` recipe: built by hand in
`Output/ports/netsurf`, with the steps below.

## The pieces

- `env.sh`: what every step uses (`source ports/netsurf/env.sh`): the
  compilers, `$NSMAKE`, `$NS_OPTIONS`, the flags.
- `netsurf.patch`, `libdom.patch`, `libcss.patch`, `libnsfb.patch`,
  `nsgenbind.patch`: the
  changes to the release tarballs (`patch -p1` in each source directory).
- `qos_surface.c`: libnsfb's surface `qos` (copied to
  `src/surface/qos.c`), on `qos_screen.cpp` (the module `display` and the
  keyboard; built to `Output/ports/netsurf/obj/qos_screen.o`).
- `duktape/duktape.h`, `duktape/duk_quickjs.cpp`: the part of Duktape's API
  that NetSurf uses, on QuickJS (copied over NetSurf's
  `content/handlers/javascript/duktape/duktape.h` and, as `duktape.cpp`,
  `duktape.c`).
- `dukky_nodes.cpp`, `dukky_selectors.cpp`: DOM operations and selectors
  (copied to the same directory; `netsurf.patch` adds them to its
  Makefile).
- `dukky_encoding.cpp`: TextDecoder and TextEncoder (Encoding Standard,
  UTF-8; `WebIDL/encoding.idl` and their `.bnd` files come with
  `netsurf.patch`).
- `dukky_dataset.cpp`: `HTMLElement.dataset`, a Proxy with native traps
  over a `DOMStringMap` (`DOMStringMap.bnd`).
- `dukky_globals.cpp`: what a page's global object gets that isn't a
  WebIDL interface, before `polyfill.js`: `CSS` (`dukky_css.cpp`: `escape`,
  `supports`), `crypto` (`dukky_crypto.cpp`: `getRandomValues`,
  `randomUUID`), `customElements` (`dukky_custom_elements.cpp`: the
  registry only, NetSurf doesn't upgrade elements), `matchMedia` and
  `MediaQueryList` (`dukky_media.cpp`: libcss matches the query against
  the page's media at the viewport's size when `matches` is read).
- `dukky_xhr.cpp`: XMLHttpRequest (https://xhr.spec.whatwg.org/) on
  NetSurf's fetchers, without CORS (copied there too; `XMLHttpRequest.bnd`
  and `WebIDL/xhr.idl` come with `netsurf.patch`).
- `polyfill-qos.js`: web APIs in JavaScript, appended to NetSurf's
  `polyfill.js`; then JakeChampion's fetch polyfill: whatwg-fetch 3.6.20
  (https://registry.npmjs.org/whatwg-fetch/-/whatwg-fetch-3.6.20.tgz,
  sha256 a5c77df8df7e140794763c4558954d50f04b5ff7fa80b0a0eec6b95f15b021af,
  MIT), its `dist/fetch.umd.js` with `whatwg-fetch.patch` (text decoded as
  UTF-8: without Blob it reads bodies as ArrayBuffers).
- `tests/`: selectors (`make_test.py`, `check.js`), XMLHttpRequest and
  fetch (`server.py PORT` serves `xhr_test.html` and `fetch_test.html`;
  in QEMU the page is `http://10.0.2.2:PORT/...`), TextDecoder and
  TextEncoder against Node's (`node codec_test.js > codec_test.html`).

## Steps

1. QuickJS: unpack `quickjs-ng-0.18.0`, apply `ports/quickjs/qos.patch`,
   build `libquickjs.a` with the QOS compiler (`-O1 -fno-lto`), put it in
   `prefix/lib` and `quickjs.h` in `prefix/include/quickjs`.
2. The ports `libpng`, `libjpeg`, `freetype` (`./ports.sh NAME`).
3. nsgenbind for the build machine (patched; `LDFLAGS= CFLAGS= $NSMAKE
   CC=$BUILD_CC PREFIX=$N/host install`), the buildsystem, then the
   libraries in dependency order with `$NSMAKE install` (libdom with
   `WITH_EXPAT_BINDING=no`).
4. NetSurf: `$NSMAKE $NS_OPTIONS` in its directory (again if nsgenbind ran
   after make chose what to compile), then `strip -o nsfb.stripped nsfb`.
   `build_all.sh` rebuilds the libraries and NetSurf from scratch (after
   flags change).

Our native files are C++ (`CXXFLAGS` in `env.sh`: C++26, no exceptions or
RTTI, since the shim leaves frames with longjmp as Duktape's errors do);
they include NetSurf's and the libraries' C headers in `extern "C"`.
libdom's headers had `namespace` as a parameter name (`libdom.patch`:
`ns_uri`). `quickjs.h` goes into `prefix/include` itself: NetSurf's
dependency step for C++ doesn't see `CXXFLAGS`.

Everything is `-O3` (`env.sh`; QuickJS by hand: `-O3 -fno-lto -D_GNU_SOURCE`,
quickjs.c takes about half a minute) on the toolchain's `-march=btver1`;
the link is without LTO.

## What the patches do

- The framebuffer frontend: the surface chosen by name (upstream picked
  the RAM surface by default: a busy loop), the window as big as the
  screen, the CA bundle and JavaScript on by default.
- Scripts: `document.currentScript`, `document.URL`, `tagName`,
  `navigator.language`, `self`, the ParentNode/ChildNode operations,
  `CharacterData.data`, selectors, HTMLCollection's members, `Attr` (a
  `Node`, as in the DOM Standard now); list indexing with string keys
  (QuickJS's proxies), the right prototypes for fragments, doctypes and
  processing instructions.
- The page's life: `document.readyState` with `readystatechange`,
  `DOMContentLoaded` (upstream never fires it), listeners added to the
  Window called (upstream: only `onload`).
- Events: every listener a target has (upstream kept one per type: its
  list was walked at the wrong stack slot), capture and bubbling listeners
  on the same node, an error in one reported without stopping the rest.
- nsgenbind: what NetSurf doesn't implement is left off, members and
  whole interfaces, so pages' feature tests see it is missing; methods are
  writable and configurable and attributes configurable, as WebIDL says;
  interface objects carry their constants and inherit from their parents'
  (pages wrap them: Sentry wraps XMLHttpRequest's open and send).
- XMLHttpRequest: the interface (WebIDL/xhr.idl), its binding, a real
  constructor; curl's fetcher takes another method than GET or POST as
  `:method NAME` in the request's headers.
- libcss: `css_select_media_query_matches` (for `matchMedia`); media
  queries with the name first (`(width >= 100px)`) had the name as their
  value and a negated operator, a `,` after a media type made the whole
  list "not all" (`print, screen`), ratios came from the wrong tokens;
  `orientation` matches (portrait: height at least the width).
- libdom: live collections that don't count their root or run past it;
  an event's target gets its listeners called once (it was on the capture
  and bubbling paths too), events that don't bubble don't.
