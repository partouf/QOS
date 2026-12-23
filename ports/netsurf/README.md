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
  `supports`), `getComputedStyle` (`dukky_computed_style.cpp`: a live,
  read-only declaration whose values are worked out when read, through a
  Proxy: a laid-out element's sizes, margins, paddings and border widths
  from its box, as browsers give them, else the computed values, from
  `box_computed_style` (the box's style, or selected when the element
  has no box); a pending rebuild of the box tree is done first
  (`html_flush_rebox`); about 70 properties, longhands and `overflow`;
  a pseudo-element, not supported yet, and a disconnected element get the
  empty declaration; `tests/computed_style_test.html`), `crypto`
  (`dukky_crypto.cpp`: `getRandomValues`,
  `randomUUID`), `customElements` (`dukky_custom_elements.cpp`: the
  registry only, NetSurf doesn't upgrade elements), `matchMedia` and
  `MediaQueryList` (`dukky_media.cpp`: libcss matches the query against
  the page's media at the viewport's size when `matches` is read), `URL`
  and `URLSearchParams` (`dukky_url.cpp` on `dukky_url_parser.cpp`, the
  URL Standard's parsing with CTRE's patterns, plain C++ that
  `tests/url_host_test.cpp` builds on the build machine).
- `dukky_inline_style.cpp`: `HTMLElement.style` (it was an empty object):
  a CSSStyleDeclaration over the `style` attribute, which holds the
  declarations (each access parses it, each change writes it back, and
  the page is restyled); the interface's members and the properties by
  name through a Proxy (`in` is true for about 190 CSS properties named
  there); `el.style = text` is nsgenbind's PutForwards to `cssText`.
  Shorthands aren't expanded (`margin` doesn't give `margin-left`) and
  values aren't checked (libcss ignores what it can't use);
  `tests/inline_style_test.html`.
- `innerHTML`'s setter keeps what comes before the `<html>` hubbub makes
  (a comment, text) and then the body's children (it took the first
  child for the html element: HTML starting with a comment set nothing).
- `dukky_serialize.cpp`: HTML serialization (the HTML Standard's
  "serializing HTML fragments") for `Element.innerHTML`'s getter (it
  returned "") and `outerHTML` (getter, and a setter that parses through
  a holder element's `innerHTML`); `tests/serialize_test.html`.
- `dukky_xhr.cpp`: XMLHttpRequest (https://xhr.spec.whatwg.org/) on
  NetSurf's fetchers, without CORS (copied there too; `XMLHttpRequest.bnd`
  and `WebIDL/xhr.idl` come with `netsurf.patch`).
- JakeChampion's fetch polyfill, appended to NetSurf's `polyfill.js` (the
  only JavaScript of ours; everything else is native): whatwg-fetch 3.6.20
  (https://registry.npmjs.org/whatwg-fetch/-/whatwg-fetch-3.6.20.tgz,
  sha256 a5c77df8df7e140794763c4558954d50f04b5ff7fa80b0a0eec6b95f15b021af,
  MIT), its `dist/fetch.umd.js` with `whatwg-fetch.patch` (text decoded as
  UTF-8: without Blob it reads bodies as ArrayBuffers).
- `tests/`: selectors (`make_test.py`, `check.js`), XMLHttpRequest and
  fetch (`server.py PORT` serves `xhr_test.html` and `fetch_test.html`;
  in QEMU the page is `http://10.0.2.2:PORT/...`), TextDecoder and
  TextEncoder against Node's (`node codec_test.js > codec_test.html`), URL
  against the web-platform-tests' data (wpt/url/resources: urltestdata.json,
  setters_tests.json): on the build machine `url_test.py` with
  `url_host_test.cpp` built, in NetSurf `url_page.py DIR > url_test.html`.
  What fails is UTS #46's mapping of non-ASCII domains, which isn't here.

## Steps

1. QuickJS: unpack `quickjs-ng-0.18.0`, apply `ports/quickjs/qos.patch`,
   build `libquickjs.a` with the QOS compiler (`-O1 -fno-lto`), put it in
   `prefix/lib` and `quickjs.h` in `prefix/include/quickjs`.
2. The ports `libpng`, `libjpeg`, `brotli`, `freetype` (after `brotli`), `expat`, `plutovg` (`./ports.sh NAME`).
3. nsgenbind for the build machine (patched; `LDFLAGS= CFLAGS= $NSMAKE
   CC=$BUILD_CC PREFIX=$N/host install`), the buildsystem, then the
   libraries in dependency order with `$NSMAKE install` (libdom with
   `WITH_EXPAT_BINDING=no`, libparserutils with `-DWITHOUT_ICONV_FILTER` in
   `CFLAGS`: its own decoders for ISO-8859-x, the Windows code pages and
   UTF-16, as the toolchain's iconv does only UTF-8).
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

CTRE (Compile Time Regular Expressions, 3.11.0,
https://github.com/hanickadot/compile-time-regular-expressions/archive/refs/tags/v3.11.0.tar.gz,
sha256 7d4b30d0bdd8864a47cceb2ab8e7c4d1846f0ec62383f8c45122435d32f19530,
Apache-2.0 with LLVM exceptions): its `single-header/ctre.hpp` into
`prefix/include`. The link takes the toolchain's `libstdc++.a`
(`-lstdc++`: the URL parser's std::string, std::vector).

Everything is `-O3` (`env.sh`; QuickJS by hand: `-O3 -fno-lto -D_GNU_SOURCE`,
quickjs.c takes about half a minute) on the toolchain's `-march=btver1`;
the link is without LTO.

`mkpatch.sh NAME OUT` makes a patch again from a changed tree (the
directory `src/NAME` against `pristine/NAME`, unpacked from the tarball).

## Testing in QEMU

On the E-350 test disk (`Output/test64-e350.img`, NetSurf in `bin/netsurf`,
the pages in `data/share/netsurf`); what they write goes to
`Output/ports/netsurf`:

- `install_test.sh`: puts the NetSurf just built onto the disk (QEMU not
  running on it).
- `drive.sh`: boots the disk and starts NetSurf through probed (`ARGS`:
  its arguments, `SHARING`, `SMP`, `MEM`, `WAIT`; `MONITOR=SOCKET`: a
  second QEMU monitor, for `screendump`; `ARGS` with
  `"--js_console=7080"`: `nsjs.py` runs JavaScript in the page).
- `run_tests.sh [PAGE:TAG...]`: the pages of `tests/` with a summary line
  (`TAG ...`), one boot each, and the first uncaught exception.
- `render_acid.sh NAME`: an Acid page (already on the disk), its face's
  area cut out (`FRAG='#top'` for acid2).
- `shots.sh SOCKET DIR`: a screenshot every 5 seconds while QEMU runs.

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
- `HTMLTemplateElement` for `<template>` (it was an unknown element) with
  `content`, a DocumentFragment (the same each time; NetSurf's parser puts
  a template's contents in as children, they move into it when read);
  `requestAnimationFrame` and `cancelAnimationFrame` (`dukky_globals.cpp`:
  about 16 ms later through `setTimeout`, with `Date.now()`);
  `tests/template_raf_test.html`.
- `insertAdjacentElement`, `insertAdjacentText` (added to `WebIDL/dom.idl`)
  and `insertAdjacentHTML` (`dukky_nodes.cpp`), as the DOM Standard and
  DOM Parsing have them; `tests/insert_adjacent_test.html`.
- `ParentNode.children` on elements, documents and fragments (it was left
  off): a live HTMLCollection of the element children (`dukky_selectors.cpp`);
  lists give `undefined` past their end (`generics.js`: it was `null`);
  `tests/children_test.html`. `HTMLInputElement.type` can be set (jQuery
  sets it while it loads).
- libdom: setting `textContent` to "" leaves no children (it left an
  empty text node: jQuery's parsed HTML started with one).
- Geometry (CSSOM View; `WebIDL/cssom-view.idl`, `dukky_geometry.cpp`):
  the offset, client and scroll sizes, `offsetParent`, `scrollTop` and
  `scrollLeft` (settable), `getBoundingClientRect` and `getClientRects`
  (DOMRect, made there), the window's `innerWidth`/`innerHeight`,
  `scrollX`/`scrollY`, `devicePixelRatio`, `scrollTo`, `scrollBy`. From the
  laid-out boxes after a pending rebuild of the box tree; an element
  without a box has 0 sizes and no rects; an inline has one rect over its
  lines. The framebuffer frontend's `get_scroll` counts a queued scroll
  (a script's `scrollTo` is seen at once); `tests/geometry_test.html`.
- `FormData` (`dukky_form_data.cpp`: the entries on the object, string
  values only, no Blob or File here; `new FormData(form)` isn't
  supported) and `XMLHttpRequest.send` of one as `multipart/form-data`;
  a `URLSearchParams` body is sent as `application/x-www-form-urlencoded`.
  `AbortController` and `AbortSignal` (`dukky_abort.cpp`: a signal is
  NetSurf's EventTarget, aborting fires `abort` once; `abort()`,
  `timeout()`, `throwIfAborted`); `tests/form_abort_test.html` (served by
  `tests/server.py`). The shim gets `duk_throw`.
- `new Event(type, init)` and `new CustomEvent(type, init)` (they couldn't
  be constructed), `CustomEvent.detail` and `initCustomEvent`
  (`dukky_events.cpp`, `CustomEvent.bnd`); libdom: `preventDefault` on an
  event that isn't cancelable does nothing; `tests/event_constructor_test.html`.
- Focus for scripts (`dukky_focus.cpp`): `focus()` and `blur()` on
  elements and the window, `document.activeElement`, `hasFocus()`; only
  focusable elements take focus; blur, focusout, focus and focusin fire as
  it moves. Not yet: NetSurf's caret in a text field follows it;
  `tests/focus_test.html`.
- The console shows an error with its stack, as browsers' do.
- `document.defaultView`, the window (it was left off).
- `document.createComment` (it was left off); a document's
  `ownerDocument` is null (it was undefined).
- nsgenbind: arguments are converted as WebIDL says: an optional one
  given as `undefined` is one not given, a `boolean` takes any value
  (ToBoolean), a number any value (ToNumber); the bindings threw (Monaco's
  `classList.toggle(name, undefined)`). `DOMTokenList.toggle` as the DOM
  Standard has it: NetSurf added present tokens and removed missing ones,
  took a missing `force` as given and returned nothing.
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
- Scripts may run 60 seconds at a stretch (NetSurf: 10), which big pages
  need on slow machines (Compiler Explorer's editor on the E-350).
- `HTMLSelectElement.options` and `selectedIndex`; in libdom, an option
  selected in a select without `multiple` unselects the others, and
  `selectedIndex = -1` selects none (it selected a NULL option).
- libdom: live collections that don't count their root or run past it;
  an event's target gets its listeners called once (it was on the capture
  and bubbling paths too), events that don't bubble don't.
- What the page shows follows its DOM: NetSurf boxed the DOM once, when
  the page was parsed, so nothing scripts changed afterwards was laid out
  or drawn. Now every change (libdom's `DOMSubtreeModified`) schedules a
  rebuild of the whole box tree 50 ms later (`html_rebox`, in `html.c`):
  built at once (`dom_to_box_now`), then the page is laid out again. What
  pointed into the old tree goes first: each node's box and libcss data,
  focus, drags, the selection, the form controls' boxes (text fields keep
  their text areas, and what was typed in them); the objects (images,
  backgrounds) go on with the new boxes of their elements, fetched once
  (a fetch again on every rebuild queued thousands and held up the
  page's own requests); iframes keep their windows and documents while
  the page has the same ones, else they are made again. Not yet:
  framesets; a script that reads sizes doesn't get the new layout first.
- libdom: setting an existing `class` attribute changes the element's
  classes (they were parsed only when the attribute was made, so
  `className = ...` didn't restyle).
- Acid2 renders as its reference (http://acid2.acidtests.org/#top; the
  only differences are 16 pixels of the eyes' anti-aliasing, off by one).
  What it took:
  - A CSS pixel is a pixel of the screen: the framebuffer frontend never
    set the dpi, so NetSurf's 90 made every length 6% short.
  - `<object>` falls back to its contents when its resource can't be
    shown: a failed fetch, a type NetSurf can't handle, an HTTP error
    status (the page remembers the element and its box tree is rebuilt;
    llcache now keeps the response's status, `content_get_http_code`).
  - Objects that come in after the page was laid out (after a rebuild)
    get the page laid out and drawn again.
  - `position: fixed`: the viewport is the containing block, and drawing
    moves the box by the scroll position (its ancestors are never skipped
    as out of view, `HAS_FIXED`). `background-attachment: fixed`: the
    viewport is the background's origin and area. Not yet: mouse clicks
    on a fixed box of a scrolled page, and redrawing it when scrolling
    copies pixels.
  - Painting order (CSS 2.1 Appendix E): the backgrounds and borders of
    in-flow blocks, then floats, then inline content, then positioned
    boxes, each float and positioned box painted whole (NetSurf painted
    in tree order; it has no `z-index`, so positioned boxes stay in tree
    order). Printing keeps the old single pass.
  - Line boxes: the strut (CSS 2.1 10.8) and a baseline: a line with an
    image or an inline-block on it has the block's line height around the
    baseline, and the image's bottom sits on it (NetSurf put images at
    the top of the line and gave image-only lines no line height).
  - libcss: a relatively positioned box with only `bottom` (or `right`)
    took the other side's unit as px (`bottom: -1em` moved it 1px): the
    `_bits` getter gives the type only.
- Logs to follow a page while it runs, independent of `-v` and cheap
  enough to leave on: `--syslog=HOST[:PORT]` streams them to a syslog
  server (QOS's `libsyslog`, UDP; `qos_logs.cpp`, copied to `desktop/`):
  `netsurf-console` has the scripts' console messages and uncaught errors,
  `netsurf-net` every fetch's start, a progress line a second and its end
  (status, bytes, time), curl's connection events (with
  `suppress_curl_debug:0` in Choices), and work of the main thread over
  0.1 s (`busy`: the scheduler's callback, how much of it went into
  rebuilding the page). Each line starts with the seconds since NetSurf
  started.
- A remote JavaScript console (`qos_js_console.cpp`, copied to
  `desktop/`): with `--js_console=PORT` NetSurf runs each UDP datagram
  it gets there in the current page and sends the result back (an element
  as its outerHTML, lists item by item, objects as JSON, an error with its
  stack); `nsjs.py [-H HOST] [-p PORT] [CODE...]` is the other side (a
  prompt without CODE). The page gets `__qosConsoleReply` for it.
- A rebuilt box tree also keeps the objects that failed (an image of a
  type NetSurf can't show, such as SVG, was fetched again on every
  rebuild); llcache keeps a response whose fetch had ended when its only
  user let it go (an image refused for its type was fetched again for
  each new element).
- `DOMException` (`dukky_dom_exception.cpp`: the constructor, `name`,
  `message`, `code`, the legacy constants; it inherits `Error`); the DOM
  operations throw it (`insertBefore`, `appendChild`, `removeChild` and
  `replaceChild` did nothing on an error, `insertBefore` also with a null
  child, which inserts at the end: jQuery's `after` lost the element);
  `replaceChildren` (`dukky_nodes.cpp`); `SVGElement` for elements in the
  SVG namespace (`WebIDL/svg.idl`, without the members SVG adds);
  `textContent` is "" for an element without text (it was undefined) and
  null for a document; strings with non-ASCII characters were cut short
  (their length in characters taken as bytes); `tests/replace_children_test.html`.
- `Intl` for en-US and the time zone UTC (QuickJS-ng has none):
  `Intl.Collator`, `NumberFormat`, `DateTimeFormat` and `Segmenter` by
  grapheme clusters (`dukky_intl*.cpp`; what en-US can't honour is a
  RangeError, the rest is left off). The formatting and comparing are
  plain C++: `tests/intl_format_test.cpp` checks them against the build
  machine's ICU (`node tests/make_intl_cases.js`) and
  `tests/intl_graphemes_test.cpp` the clusters against Unicode's
  GraphemeBreakTest.txt; `make_unicode_tables.py` writes
  `dukky_intl_unicode.cpp` from Debian's unicode-data;
  `tests/intl_test.html`. ICU4C instead: `Docs/OpenWork.md`.
- Floats inside a relatively positioned box are painted with that box
  (in its floats phase, `redraw.c`): painted from their float container
  outside it, the box's background covered them (GoldenLayout's panes are
  floats in its root).
- `Node.isConnected` and `getRootNode()` (Monaco drew nothing: it draws
  only an editor that is connected); `TextDecoder` decodes UTF-16LE and
  UTF-16BE too (Monaco builds its lines' HTML as UTF-16 code units).
  The remote console's replies come in pieces that fit a datagram.
- SVG: libsvgtiny 0.1.8 (`NETSURF_USE_NSSVG=YES`; it parses with
  libdom's XML binding, on the port `expat`), drawn by the framebuffer
  frontend's path plotter, which did nothing ("path unimplemented"): now
  PlutoVG (the port `plutovg`), anti-aliased, straight into the
  framebuffer. Build the two ports first (`QOS_64=1 QOS_CPU=e350
  ./ports.sh expat plutovg`). libsvgtiny is SVG Tiny: no `<style>`, no
  CSS classes.
- Generated content (CSS 2.1 12.1): `::before` and `::after` with their
  `content` (strings, escapes, `attr()`, quotes; counters and images in
  `content` are left off) as the element's first or last content, inline,
  inline-block or block, on blocks and inlines (NetSurf only made an
  empty box for a block-level one); `tests/generated_content_test.html`
  (served by `tests/server.py`).
- CSS custom properties and `var()` (libcss): `--name` lexes as one
  identifier; `--name: value` and declarations with `var()` are kept as
  text (two opcodes, `bytecode.h`); selection ranks them like any
  declaration, one with `var()` taking the longhands it would set (from
  `name: unset`); composing with the parent's style gives the element's
  custom properties (`select/custom.c`: inherited, then its own, `initial`
  and `inherit`, cycles) and applies the declarations with their `var()`
  substituted (fallbacks, nesting; one that fails is `unset`), parsed once
  per text; the root, not composed, at the end of selection.
  `tests/custom_properties_test.html`.
- Selector lists (Selectors Level 4, libcss): `:is()`, `:where()` and
  `:not()` with a list of selectors, complex ones too, forgiving (an
  argument that doesn't parse is left out); `:is()` and `:not()` count
  their most specific argument, `:where()` nothing. libcss had only
  `:not()` of one simple selector and dropped the rest (Font Awesome's
  `:is(.fas, …, .fa)::before`); `tests/selector_list_test.html`.
- Web fonts (`@font-face`): the fonts of a page's style sheets
  (`css_stylesheet_font_faces`, libcss) are fetched once per URL into a
  registry (`desktop/webfonts.c`, `content/handlers/html/webfonts.c`)
  and the page is laid out again; the framebuffer frontend's font code
  uses a registered face for the first family of the style that has one
  (the nearest weight; FreeType from memory, WOFF and WOFF2 too: the port
  `freetype` with zlib and `brotli`), and its generic faces for
  characters the web font lacks. Its own widgets' font styles left
  `families` unset (they were never read). libcss: `content` takes the
  alternative text after `/` (CSS Generated Content Level 3; left out),
  and a substituted `font-family` of names only gets the browser's
  default (the selection's handler, kept for composing). Compiler
  Explorer's Font Awesome 7 icons show. Not yet: `@supports`.
- `background-size` (libcss: a new property through its generator,
  `select_config.py`; NetSurf draws the image at that size: `auto`,
  `cover`, `contain`, lengths, percentages, a side kept in proportion)
  and `background-position` in all of CSS 3's forms (one to four values;
  offsets from the right and bottom edges, `right .75rem center`, as two
  flags with the lengths). Bootstrap's select chevrons were drawn at the
  SVG's own size at the left. `tests/background_size_test.html`, checked
  by pixels with `tests/background_size_check.py`. Not yet: the
  `background` shorthand's `/ size`.
- Uncaught exceptions are reported to the page (HTML, "report an
  exception"): `window.onerror(message, filename, lineno, colno, error)`
  (`true` cancels) and an `ErrorEvent` "error" to the window's listeners,
  from timers, listeners and scripts alike (`dukky_dump_error`, once: not
  for an error while reporting one). Before, they were only logged, so
  pages (and checks made through the JS console) never saw them: Monaco
  rethrows its caught render errors from a `setTimeout`. `ErrorEvent` can
  be constructed (`dukky_events.cpp`), `window.dispatchEvent` reaches the
  window's listeners (it did nothing for a target that isn't a node), and
  inline scripts are named by the document's URL (was `?inline script?`).
  `tests/error_report_test.html`.
- The framebuffer scheduler runs callbacks due together in the order of
  their times (it added each at the list's front: a page's
  `setTimeout(f, 10)` ran before its `setTimeout(g, 0)`).
- DOM `Range` (`dukky_range.cpp`): `new Range()`,
  `document.createRange()`, its boundary points, attributes,
  `cloneRange`, `toString`, and `getClientRects`/`getBoundingClientRect`
  from the text boxes (each text box knows its text node and where its
  text starts in it, `qos_text_node`/`qos_text_start`; the x measured with
  the box's font; whitespace collapsed as box construction does). Not a
  live range; not the methods that change the tree, nor comparing.
  Monaco reads the cursor's place through it before every paint: the
  exception (no `createRange`) skipped the rest of its preparation, and
  the gutter drew new lines with old overlay data ("undefinedundefined",
  missing colours). `tests/range_test.html`.
- Canvas 2D drawing with PlutoVG (`dukky_canvas.cpp`): the state
  (`save`/`restore`, styles, `globalAlpha`, `globalCompositeOperation`'s
  Porter-Duff operators, the line's settings and dashes, `font`,
  `textAlign`, `textBaseline`), transforms, paths (`moveTo` to
  `roundRect`; points transformed when added, as the spec has it), `fill`,
  `stroke`, `clip`, the rectangles, colours in CSS's forms, linear and
  radial gradients, `fillText`/`strokeText`/`measureText` with the
  frontend's font files of the generic families (`desktop/font_files.h`,
  set by the framebuffer's font code), `drawImage` of a canvas or a loaded
  `img`. NetSurf's context keeps the pixels in a bitmap (RGBA, alpha not
  premultiplied); the drawing goes to a PlutoVG surface and is copied in
  (scheduled, and before the bitmap is read). Not yet: patterns, Path2D,
  shadows, filters, `isPointInPath`, `getTransform`, the blend modes, web
  fonts in text. Monaco's minimap threw on every paint without it.
  Fixed on the way: `getImageData` read nothing but from 0, 0 (the copy's
  offset was 0, not -x, -y). `tests/canvas_test.html` (pixels through
  `getImageData`).
