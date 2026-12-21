/* NetSurf on QOS: web APIs NetSurf lacks, in JavaScript (QuickJS runs it),
 * added to the end of NetSurf's polyfill.js (ports/netsurf.sh), which runs
 * in every page before its scripts. Only where the page's window has none
 * that works: NetSurf names every WebIDL interface, as a function that
 * can't be constructed. */

/* Whether new Class(...argument) works */
function qosCanConstruct(Class, ...argument) {
  try {
    new Class(...argument);
    return true;
  } catch (e) {
    return false;
  }
}

/* URLSearchParams and URL (WHATWG URL Standard, for the URLs web pages use:
 * special schemes with a host, others as an opaque path; no IDNA or IPv6
 * normalisation) */
(function (global) {
  'use strict';
  const hasUrl = typeof global.URL === 'function' && qosCanConstruct(global.URL, 'http://a/');
  const hasParams = typeof global.URLSearchParams === 'function' && qosCanConstruct(global.URLSearchParams, '');
  if (hasUrl && hasParams) {
    return;
  }

  function encodeForm(text) {
    return encodeURIComponent(text).replace(/%20/g, '+').replace(/[!'()~]/g, function (c) {
      return '%' + c.charCodeAt(0).toString(16).toUpperCase();
    });
  }

  function decodeForm(text) {
    try {
      return decodeURIComponent(text.replace(/\+/g, ' '));
    } catch (e) {
      return text;
    }
  }

  class URLSearchParams {
    #list = [];
    #url = null;

    constructor(init = '') {
      if (typeof init === 'object' && init !== null) {
        if (init instanceof URLSearchParams) {
          this.#list = init.#list.map(([k, v]) => [k, v]);
        } else if (typeof init[Symbol.iterator] === 'function') {
          for (const pair of init) {
            const entry = Array.from(pair);
            if (entry.length !== 2) {
              throw new TypeError('URLSearchParams: each pair needs a name and a value');
            }
            this.#list.push([String(entry[0]), String(entry[1])]);
          }
        } else {
          for (const key of Object.keys(init)) {
            this.#list.push([key, String(init[key])]);
          }
        }
      } else {
        this.#parse(String(init));
      }
    }

    #parse(text) {
      this.#list = [];
      if (text.startsWith('?')) {
        text = text.slice(1);
      }
      for (const part of text.split('&')) {
        if (part === '') {
          continue;
        }
        const at = part.indexOf('=');
        const name = at < 0 ? part : part.slice(0, at);
        const value = at < 0 ? '' : part.slice(at + 1);
        this.#list.push([decodeForm(name), decodeForm(value)]);
      }
    }

    /* the URL these belong to (url.searchParams) */
    static _attach(params, url, query) {
      params.#url = url;
      params.#parse(query);
    }

    #update() {
      if (this.#url !== null) {
        this.#url._setQueryFromParams(this.toString());
      }
    }

    get size() { return this.#list.length; }
    append(name, value) { this.#list.push([String(name), String(value)]); this.#update(); }
    delete(name, value) {
      name = String(name);
      this.#list = this.#list.filter(([k, v]) => !(k === name && (value === undefined || v === String(value))));
      this.#update();
    }
    get(name) {
      name = String(name);
      const found = this.#list.find(([k]) => k === name);
      return found ? found[1] : null;
    }
    getAll(name) { name = String(name); return this.#list.filter(([k]) => k === name).map(([, v]) => v); }
    has(name, value) {
      name = String(name);
      return this.#list.some(([k, v]) => k === name && (value === undefined || v === String(value)));
    }
    set(name, value) {
      name = String(name);
      value = String(value);
      const at = this.#list.findIndex(([k]) => k === name);
      if (at < 0) {
        this.#list.push([name, value]);
      } else {
        this.#list[at][1] = value;
        this.#list = this.#list.filter(([k], i) => k !== name || i === at);
      }
      this.#update();
    }
    sort() {
      this.#list.sort((a, b) => (a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0));
      this.#update();
    }
    forEach(callback, thisArg) {
      for (const [k, v] of this.#list) {
        callback.call(thisArg, v, k, this);
      }
    }
    *entries() { for (const [k, v] of this.#list) yield [k, v]; }
    *keys() { for (const [k] of this.#list) yield k; }
    *values() { for (const [, v] of this.#list) yield v; }
    [Symbol.iterator]() { return this.entries(); }
    toString() { return this.#list.map(([k, v]) => encodeForm(k) + '=' + encodeForm(v)).join('&'); }
    get [Symbol.toStringTag]() { return 'URLSearchParams'; }
  }

  const SPECIAL = { 'ftp:': '21', 'file:': '', 'http:': '80', 'https:': '443', 'ws:': '80', 'wss:': '443' };

  /* a path's dot segments resolved (RFC 3986 5.2.4) */
  function removeDots(path) {
    const out = [];
    const segments = path.split('/');
    for (let i = 0; i < segments.length; i++) {
      const segment = segments[i];
      const isLast = i === segments.length - 1;
      if (segment === '..' || segment.toLowerCase() === '%2e%2e') {
        if (out.length > 1) {
          out.pop();
        }
        if (isLast) {
          out.push('');
        }
      } else if (segment === '.' || segment.toLowerCase() === '%2e') {
        if (isLast) {
          out.push('');
        }
      } else {
        out.push(segment);
      }
    }
    return out.join('/');
  }

  /* what may stay in each part unescaped: everything printable but these */
  function escapePart(text, extra) {
    let result = '';
    for (const ch of text) {
      const code = ch.codePointAt(0);
      if (code <= 0x20 || code >= 0x7f || extra.includes(ch)) {
        result += encodeURIComponent(ch) === ch ? '%' + code.toString(16).toUpperCase() : encodeURIComponent(ch);
      } else {
        result += ch;
      }
    }
    return result;
  }

  const URL_PATTERN = /^([a-zA-Z][a-zA-Z0-9+.\-]*:)?(\/\/([^\/?#]*))?([^?#]*)(\?[^#]*)?(#.*)?$/;
  const AUTHORITY_PATTERN = /^(?:([^:@]*)(?::([^@]*))?@)?(\[[^\]]*\]|[^:]*)(?::(\d*))?$/;

  class URL {
    #protocol = '';
    #username = '';
    #password = '';
    #hostname = '';
    #port = '';
    #pathname = '';
    #search = '';
    #hash = '';
    #hasAuthority = false;
    #searchParams;

    constructor(url, base) {
      url = String(url).replace(/^[\u0000-\u0020]+|[\u0000-\u0020]+$/g, '').replace(/[\t\n\r]/g, '');
      const parsed = URL_PATTERN.exec(url);
      if (parsed === null) {
        throw new TypeError('Invalid URL: ' + url);
      }
      let [, protocol, , authority, path, search, hash] = parsed;
      if (protocol !== undefined && protocol.toLowerCase() in SPECIAL) {
        path = path.replace(/\\/g, '/');
      }
      if (protocol === undefined) {
        if (base === undefined) {
          throw new TypeError('Invalid URL: ' + url);
        }
        const baseUrl = base instanceof URL ? base : new URL(base);
        this.#protocol = baseUrl.#protocol;
        if (authority !== undefined) {
          this.#setAuthority(authority);
          this.#pathname = removeDots(path || '/');
        } else {
          this.#hasAuthority = baseUrl.#hasAuthority;
          this.#username = baseUrl.#username;
          this.#password = baseUrl.#password;
          this.#hostname = baseUrl.#hostname;
          this.#port = baseUrl.#port;
          if (path === '') {
            this.#pathname = baseUrl.#pathname;
            if (search === undefined) {
              search = baseUrl.#search;
            }
          } else if (path.startsWith('/')) {
            this.#pathname = removeDots(path);
          } else {
            const dir = baseUrl.#pathname.slice(0, baseUrl.#pathname.lastIndexOf('/') + 1);
            this.#pathname = removeDots((dir || (baseUrl.#hasAuthority ? '/' : '')) + path);
          }
        }
      } else {
        this.#protocol = protocol.toLowerCase();
        if (authority !== undefined) {
          this.#setAuthority(authority);
          this.#pathname = removeDots(path || (this.#isSpecial() ? '/' : ''));
        } else if (this.#isSpecial() && this.#protocol !== 'file:') {
          /* "http:example.com/x": special schemes always have a host */
          const rest = path.replace(/^\/*/, '');
          const slash = rest.search(/[\/]/);
          this.#setAuthority(slash < 0 ? rest : rest.slice(0, slash));
          this.#pathname = removeDots(slash < 0 ? '/' : rest.slice(slash));
        } else {
          this.#pathname = path;
        }
      }
      this.#pathname = escapePart(this.#pathname, '"<>`{}');
      this.#search = search === undefined || search === '?' ? '' : escapePart(search, '"<>' + (this.#isSpecial() ? "'" : ''));
      this.#hash = hash === undefined || hash === '#' ? '' : escapePart(hash, '"<>`');
      this.#searchParams = new URLSearchParams();
      URLSearchParams._attach(this.#searchParams, this, this.#search);
    }

    #isSpecial() { return this.#protocol in SPECIAL; }

    #setAuthority(authority) {
      const parts = AUTHORITY_PATTERN.exec(authority);
      if (parts === null) {
        throw new TypeError('Invalid URL authority: ' + authority);
      }
      this.#hasAuthority = true;
      this.#username = parts[1] ? escapePart(parts[1], '"<>`#?{}/:;=@[\\]^|') : '';
      this.#password = parts[2] ? escapePart(parts[2], '"<>`#?{}/:;=@[\\]^|') : '';
      this.#hostname = this.#isSpecial() ? parts[3].toLowerCase() : parts[3];
      if (this.#isSpecial() && this.#protocol !== 'file:' && this.#hostname === '') {
        throw new TypeError('Invalid URL: no host');
      }
      const port = parts[4] || '';
      if (port !== '' && Number(port) > 65535) {
        throw new TypeError('Invalid URL port: ' + port);
      }
      this.#port = port === '' || SPECIAL[this.#protocol] === String(Number(port)) ? '' : String(Number(port));
    }

    _setQueryFromParams(query) {
      this.#search = query === '' ? '' : '?' + query;
    }

    static canParse(url, base) {
      try {
        new URL(url, base);
        return true;
      } catch (e) {
        return false;
      }
    }

    static parse(url, base) {
      try {
        return new URL(url, base);
      } catch (e) {
        return null;
      }
    }

    get href() {
      let result = this.#protocol;
      if (this.#hasAuthority) {
        result += '//';
        if (this.#username !== '' || this.#password !== '') {
          result += this.#username + (this.#password !== '' ? ':' + this.#password : '') + '@';
        }
        result += this.host;
      }
      return result + this.#pathname + this.#search + this.#hash;
    }
    set href(value) {
      const parsed = new URL(value);
      this.#protocol = parsed.#protocol;
      this.#username = parsed.#username;
      this.#password = parsed.#password;
      this.#hostname = parsed.#hostname;
      this.#port = parsed.#port;
      this.#pathname = parsed.#pathname;
      this.#search = parsed.#search;
      this.#hash = parsed.#hash;
      this.#hasAuthority = parsed.#hasAuthority;
      URLSearchParams._attach(this.#searchParams, this, this.#search);
    }
    get origin() {
      if (this.#protocol === 'blob:') {
        try {
          return new URL(this.#pathname).origin;
        } catch (e) {
          return 'null';
        }
      }
      return this.#isSpecial() && this.#protocol !== 'file:' ? this.#protocol + '//' + this.host : 'null';
    }
    get protocol() { return this.#protocol; }
    set protocol(value) {
      const protocol = String(value).replace(/:.*$/, '').toLowerCase() + ':';
      if (/^[a-z][a-z0-9+.\-]*:$/.test(protocol) && (protocol in SPECIAL) === this.#isSpecial()) {
        this.#protocol = protocol;
        if (SPECIAL[protocol] === this.#port) {
          this.#port = '';
        }
      }
    }
    get username() { return this.#username; }
    set username(value) { if (this.#hasAuthority) this.#username = escapePart(String(value), '"<>`#?{}/:;=@[\\]^|'); }
    get password() { return this.#password; }
    set password(value) { if (this.#hasAuthority) this.#password = escapePart(String(value), '"<>`#?{}/:;=@[\\]^|'); }
    get host() { return this.#hostname + (this.#port !== '' ? ':' + this.#port : ''); }
    set host(value) { if (this.#hasAuthority) this.#setAuthority(String(value)); }
    get hostname() { return this.#hostname; }
    set hostname(value) { if (this.#hasAuthority) this.#hostname = this.#isSpecial() ? String(value).toLowerCase() : String(value); }
    get port() { return this.#port; }
    set port(value) {
      const port = String(value).replace(/\D.*$/, '');
      if (this.#hasAuthority && (port === '' || Number(port) <= 65535)) {
        this.#port = port === '' || SPECIAL[this.#protocol] === String(Number(port)) ? '' : String(Number(port));
      }
    }
    get pathname() { return this.#pathname; }
    set pathname(value) {
      let path = String(value);
      if (this.#hasAuthority && !path.startsWith('/')) {
        path = '/' + path;
      }
      this.#pathname = escapePart(removeDots(path), '"<>`{}?#');
    }
    get search() { return this.#search === '?' ? '' : this.#search; }
    set search(value) {
      const search = String(value).replace(/^\?/, '');
      this.#search = search === '' ? '' : '?' + escapePart(search, '"<>#' + (this.#isSpecial() ? "'" : ''));
      URLSearchParams._attach(this.#searchParams, this, this.#search);
    }
    get searchParams() { return this.#searchParams; }
    get hash() { return this.#hash === '#' ? '' : this.#hash; }
    set hash(value) {
      const hash = String(value).replace(/^#/, '');
      this.#hash = hash === '' ? '' : '#' + escapePart(hash, '"<>`');
    }
    toString() { return this.href; }
    toJSON() { return this.href; }
    get [Symbol.toStringTag]() { return 'URL'; }
  }

  if (!hasParams) {
    global.URLSearchParams = URLSearchParams;
  }
  if (!hasUrl) {
    global.URL = URL;
  }
})(globalThis);

/* customElements: the registry only. NetSurf's DOM doesn't upgrade elements
 * to the classes defined here, so custom elements stay plain ones. */
(function (global) {
  'use strict';
  if (typeof global.customElements === 'object' && global.customElements !== null) {
    return;
  }
  class CustomElementRegistry {
    #definitions = new Map();
    #waiting = new Map();
    define(name, constructor, options) {
      name = String(name);
      if (!/^[a-z][.0-9_a-z\u00b7\u00c0-\uffff]*-[\-.0-9_a-z\u00b7\u00c0-\uffff]*$/.test(name)) {
        throw new SyntaxError("'" + name + "' is not a valid custom element name");
      }
      if (this.#definitions.has(name)) {
        throw new Error("'" + name + "' has already been defined as a custom element");
      }
      this.#definitions.set(name, constructor);
      const waiting = this.#waiting.get(name);
      if (waiting !== undefined) {
        this.#waiting.delete(name);
        waiting.resolve(constructor);
      }
    }
    get(name) { return this.#definitions.get(String(name)); }
    getName(constructor) {
      for (const [name, defined] of this.#definitions) {
        if (defined === constructor) {
          return name;
        }
      }
      return null;
    }
    whenDefined(name) {
      name = String(name);
      if (this.#definitions.has(name)) {
        return Promise.resolve(this.#definitions.get(name));
      }
      if (!this.#waiting.has(name)) {
        let resolve;
        const promise = new Promise(r => { resolve = r; });
        this.#waiting.set(name, { promise, resolve });
      }
      return this.#waiting.get(name).promise;
    }
    upgrade() {}
  }
  global.CustomElementRegistry = CustomElementRegistry;
  global.customElements = new CustomElementRegistry();
})(globalThis);

/* crypto.getRandomValues and crypto.randomUUID, from the system's random
 * numbers (duk_quickjs.cpp's __qos_fill_random); no crypto.subtle */
(function (global) {
  'use strict';
  const fill = global.__qos_fill_random;
  delete global.__qos_fill_random;
  if (typeof fill !== 'function' || (typeof global.crypto === 'object' && global.crypto !== null)) {
    return;
  }
  const INTEGER_ARRAYS = [Int8Array, Uint8Array, Uint8ClampedArray, Int16Array, Uint16Array, Int32Array,
    Uint32Array, BigInt64Array, BigUint64Array];
  class Crypto {
    getRandomValues(array) {
      if (!INTEGER_ARRAYS.some(type => array instanceof type)) {
        throw new TypeError('getRandomValues: an integer typed array is needed');
      }
      if (array.byteLength > 65536) {
        throw new RangeError('getRandomValues: at most 65536 bytes');
      }
      return fill(array);
    }
    randomUUID() {
      const bytes = fill(new Uint8Array(16));
      bytes[6] = (bytes[6] & 0x0f) | 0x40;
      bytes[8] = (bytes[8] & 0x3f) | 0x80;
      const hex = Array.from(bytes, b => b.toString(16).padStart(2, '0')).join('');
      return hex.slice(0, 8) + '-' + hex.slice(8, 12) + '-' + hex.slice(12, 16) + '-' + hex.slice(16, 20) + '-' + hex.slice(20);
    }
  }
  global.Crypto = Crypto;
  global.crypto = new Crypto();
})(globalThis);

/* CSS.escape (CSSOM, "serialize an identifier") and CSS.supports, which
 * answers no: NetSurf doesn't tell what its CSS engine supports */
(function (global) {
  'use strict';
  const existing = typeof global.CSS === 'object' && global.CSS !== null ? global.CSS : {};
  if (typeof existing.escape === 'function') {
    return;
  }
  existing.escape = function escape(value) {
    if (arguments.length === 0) {
      throw new TypeError('CSS.escape: an argument is needed');
    }
    const text = String(value);
    let result = '';
    for (let i = 0; i < text.length; i++) {
      const code = text.charCodeAt(i);
      if (code === 0) {
        result += '\uFFFD';
      } else if ((code >= 0x1 && code <= 0x1f) || code === 0x7f
          || (i === 0 && code >= 0x30 && code <= 0x39)
          || (i === 1 && code >= 0x30 && code <= 0x39 && text.charCodeAt(0) === 0x2d)) {
        result += '\\' + code.toString(16) + ' ';
      } else if (i === 0 && code === 0x2d && text.length === 1) {
        result += '\\' + text.charAt(i);
      } else if (code >= 0x80 || code === 0x2d || code === 0x5f || (code >= 0x30 && code <= 0x39)
          || (code >= 0x41 && code <= 0x5a) || (code >= 0x61 && code <= 0x7a)) {
        result += text.charAt(i);
      } else {
        result += '\\' + text.charAt(i);
      }
    }
    return result;
  };
  if (typeof existing.supports !== 'function') {
    existing.supports = function supports() {
      return false;
    };
  }
  global.CSS = existing;
})(globalThis);

/* matchMedia: (min|max)-(width|height) in px from the window's size when
 * NetSurf gives one, "screen" and "all"; everything else doesn't match.
 * Listeners are kept but never called (the answers don't change). */
(function (global) {
  'use strict';
  if (typeof global.matchMedia === 'function') {
    return;
  }
  function size(name) {
    const value = Number(global[name]);
    return Number.isFinite(value) && value > 0 ? value : null;
  }
  function matchesFeature(feature) {
    const parts = /^\(\s*(min|max)-(width|height)\s*:\s*([\d.]+)px\s*\)$/.exec(feature.trim());
    if (parts !== null) {
      const actual = size(parts[2] === 'width' ? 'innerWidth' : 'innerHeight');
      if (actual === null) {
        return false;
      }
      const limit = Number(parts[3]);
      return parts[1] === 'min' ? actual >= limit : actual <= limit;
    }
    return /^(screen|all)$/i.test(feature.trim());
  }
  function matches(query) {
    return query.split(',').some(part => {
      const words = part.trim();
      if (words === '') {
        return false;
      }
      const negated = /^not\s+/i.test(words);
      const all = words.replace(/^(not|only)\s+/i, '').split(/\s+and\s+/i).every(matchesFeature);
      return negated ? !all : all;
    });
  }
  class MediaQueryList {
    #media;
    #matches;
    onchange = null;
    constructor(media) {
      this.#media = media;
      this.#matches = matches(media);
    }
    get media() { return this.#media; }
    get matches() { return this.#matches; }
    addListener() {}
    removeListener() {}
    addEventListener() {}
    removeEventListener() {}
    dispatchEvent() { return true; }
  }
  global.MediaQueryList = MediaQueryList;
  global.matchMedia = function matchMedia(query) {
    return new MediaQueryList(String(query));
  };
})(globalThis);

/* The prototype of the static NodeLists of querySelectorAll, which are
 * arrays (dukky_selectors.cpp): a NodeList whose length, items and iteration
 * are the array's */
(function (global) {
  var proto = Object.create(global.NodeList ? global.NodeList.prototype : Object.prototype);
  for (var name of ['forEach', 'entries', 'keys', 'values', Symbol.iterator]) {
    Object.defineProperty(proto, name, { value: Array.prototype[name], writable: true, configurable: true });
  }
  Object.defineProperty(proto, 'item', {
    value: function item(index) {
      var node = this[index >>> 0];
      return node === undefined ? null : node;
    },
    writable: true, configurable: true,
  });
  Object.defineProperty(global, '__qosStaticNodeList', { value: proto });
})(globalThis);

/* HTMLElement.dataset (HTML, "DOMStringMap"): the element's data-*
 * attributes by their camel-cased names, live */
(function (global) {
  'use strict';
  const HTMLElement = global.HTMLElement;
  if (!HTMLElement || 'dataset' in HTMLElement.prototype) {
    return;
  }
  /* data-foo-bar is fooBar: a "-" before a lower-case ASCII letter goes and
   * the letter is upper-cased */
  function propertyOf(attribute) {
    return attribute.slice(5).replace(/-([a-z])/g, (match, letter) => letter.toUpperCase());
  }
  /* fooBar is data-foo-bar; undefined where the name can't be one */
  function attributeOf(property) {
    if (/-[a-z]/.test(property)) {
      return undefined;
    }
    return 'data-' + property.replace(/[A-Z]/g, (letter) => '-' + letter.toLowerCase());
  }
  function names(element) {
    const result = [];
    const attributes = element.attributes;
    for (let i = 0; i < attributes.length; i++) {
      const name = attributes[i].name;
      if (name.startsWith('data-')) {
        result.push(propertyOf(name));
      }
    }
    return result;
  }
  const maps = new WeakMap();
  function datasetOf(element) {
    let map = maps.get(element);
    if (map !== undefined) {
      return map;
    }
    map = new Proxy(Object.create(null), {
      get(target, key) {
        if (typeof key !== 'string') {
          return undefined;
        }
        const attribute = attributeOf(key);
        if (attribute === undefined || !element.hasAttribute(attribute)) {
          return undefined;
        }
        return element.getAttribute(attribute);
      },
      set(target, key, value) {
        const attribute = typeof key === 'string' ? attributeOf(key) : undefined;
        if (attribute === undefined) {
          throw new SyntaxError("'" + String(key) + "' can't be a data attribute's name");
        }
        element.setAttribute(attribute, String(value));
        return true;
      },
      has(target, key) {
        const attribute = typeof key === 'string' ? attributeOf(key) : undefined;
        return attribute !== undefined && element.hasAttribute(attribute);
      },
      deleteProperty(target, key) {
        const attribute = typeof key === 'string' ? attributeOf(key) : undefined;
        if (attribute !== undefined) {
          element.removeAttribute(attribute);
        }
        return true;
      },
      ownKeys() {
        return names(element);
      },
      getOwnPropertyDescriptor(target, key) {
        const attribute = typeof key === 'string' ? attributeOf(key) : undefined;
        if (attribute === undefined || !element.hasAttribute(attribute)) {
          return undefined;
        }
        return { value: element.getAttribute(attribute), writable: true, enumerable: true, configurable: true };
      },
      defineProperty(target, key, descriptor) {
        const attribute = typeof key === 'string' ? attributeOf(key) : undefined;
        if (attribute === undefined || !('value' in descriptor)) {
          return false;
        }
        element.setAttribute(attribute, String(descriptor.value));
        return true;
      },
    });
    maps.set(element, map);
    return map;
  }
  Object.defineProperty(HTMLElement.prototype, 'dataset', {
    get: function dataset() {
      return datasetOf(this);
    },
    enumerable: true,
    configurable: true,
  });
})(globalThis);

/* WebIDL: an interface's constants are on its interface object as well as
 * its prototype, and an interface object inherits from its parent's
 * (Node.ELEMENT_NODE, Element.ELEMENT_NODE, XMLHttpRequest.DONE); NetSurf
 * puts the constants on the prototypes only. NetSurf's interface objects
 * are on Window.prototype. */
(function (global) {
  'use strict';
  const objects = new Map();
  for (let holder = global; holder !== null && holder !== Object.prototype; holder = Object.getPrototypeOf(holder)) {
    for (const name of Object.getOwnPropertyNames(holder)) {
      const descriptor = Object.getOwnPropertyDescriptor(holder, name);
      const value = descriptor !== undefined ? descriptor.value : undefined;
      if (typeof value === 'function' && /^[A-Z]/.test(name) && value.prototype !== null &&
          typeof value.prototype === 'object' && !objects.has(value.prototype)) {
        objects.set(value.prototype, value);
      }
    }
  }
  for (const [prototype, object] of objects) {
    for (const key of Object.getOwnPropertyNames(prototype)) {
      const descriptor = Object.getOwnPropertyDescriptor(prototype, key);
      if ('value' in descriptor && !descriptor.writable && typeof descriptor.value === 'number' &&
          !Object.prototype.hasOwnProperty.call(object, key)) {
        Object.defineProperty(object, key, { value: descriptor.value, enumerable: true });
      }
    }
    const parent = objects.get(Object.getPrototypeOf(prototype));
    /* (NetSurf's come from another realm: not this Function.prototype) */
    if (parent !== undefined && Object.getPrototypeOf(object) !== parent) {
      Object.setPrototypeOf(object, parent);
    }
  }
})(globalThis);

/* TextEncoder and TextDecoder (Encoding Standard), UTF-8 only: what
 * QuickJS doesn't have; the fetch polyfill decodes bodies with it */
(function (global) {
  'use strict';
  if (typeof global.TextDecoder === 'function' && typeof global.TextEncoder === 'function') {
    return;
  }
  const labels = ['unicode-1-1-utf-8', 'unicode11utf8', 'unicode20utf8', 'utf-8', 'utf8', 'x-unicode20utf8'];

  function bytesOf(input) {
    if (input === undefined) {
      return new Uint8Array(0);
    }
    if (input instanceof ArrayBuffer) {
      return new Uint8Array(input);
    }
    if (ArrayBuffer.isView(input)) {
      return new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
    }
    throw new TypeError("TextDecoder.decode: the input isn't an ArrayBuffer or a view of one");
  }

  class TextDecoder {
    #fatal;
    #ignoreBOM;
    #pending = [];	/* bytes of a sequence not finished in the last stream chunk */
    #seenBOM = false;
    constructor(label = 'utf-8', options = {}) {
      const name = String(label).trim().toLowerCase();
      if (!labels.includes(name)) {
        throw new RangeError("TextDecoder: '" + label + "' isn't supported (only UTF-8)");
      }
      this.#fatal = Boolean(options && options.fatal);
      this.#ignoreBOM = Boolean(options && options.ignoreBOM);
    }
    get encoding() { return 'utf-8'; }
    get fatal() { return this.#fatal; }
    get ignoreBOM() { return this.#ignoreBOM; }
    decode(input, options = {}) {
      const stream = Boolean(options && options.stream);
      let bytes = bytesOf(input);
      if (this.#pending.length > 0) {
        const joined = new Uint8Array(this.#pending.length + bytes.length);
        joined.set(this.#pending, 0);
        joined.set(bytes, this.#pending.length);
        bytes = joined;
        this.#pending = [];
      }
      let text = '';
      let chunk = [];
      let i = 0;
      const error = () => {
        if (this.#fatal) {
          this.#pending = [];
          this.#seenBOM = false;
          throw new TypeError('TextDecoder: the data is not valid UTF-8');
        }
        chunk.push(0xFFFD);
      };
      while (i < bytes.length) {
        const byte = bytes[i];
        let needed = 0;
        let code = 0;
        let lower = 0x80;
        let upper = 0xBF;
        if (byte < 0x80) {
          chunk.push(byte);
          i++;
        } else {
          if (byte >= 0xC2 && byte <= 0xDF) {
            needed = 1;
            code = byte & 0x1F;
          } else if (byte >= 0xE0 && byte <= 0xEF) {
            if (byte === 0xE0) lower = 0xA0;
            if (byte === 0xED) upper = 0x9F;
            needed = 2;
            code = byte & 0x0F;
          } else if (byte >= 0xF0 && byte <= 0xF4) {
            if (byte === 0xF0) lower = 0x90;
            if (byte === 0xF4) upper = 0x8F;
            needed = 3;
            code = byte & 0x07;
          } else {
            error();
            i++;
            continue;
          }
          let j = 1;
          let valid = true;
          for (; j <= needed; j++) {
            if (i + j >= bytes.length) {
              break;
            }
            const next = bytes[i + j];
            if (next < lower || next > upper) {
              valid = false;
              break;
            }
            lower = 0x80;
            upper = 0xBF;
            code = (code << 6) | (next & 0x3F);
          }
          if (valid && j <= needed) {
            /* the input ends inside a sequence */
            if (stream) {
              this.#pending = Array.from(bytes.subarray(i));
              break;
            }
            error();
            break;
          }
          if (!valid) {
            error();
            i += j;
            continue;
          }
          chunk.push(code);
          i += needed + 1;
        }
        if (chunk.length >= 8192) {
          text += String.fromCodePoint(...chunk);
          chunk = [];
        }
      }
      text += String.fromCodePoint(...chunk);
      if (!this.#ignoreBOM && !this.#seenBOM && text.length > 0) {
        this.#seenBOM = true;
        if (text.charCodeAt(0) === 0xFEFF) {
          text = text.slice(1);
        }
      }
      if (!stream) {
        this.#seenBOM = false;
      }
      return text;
    }
  }

  class TextEncoder {
    get encoding() { return 'utf-8'; }
    encode(input = '') {
      const text = String(input);
      const bytes = [];
      for (let i = 0; i < text.length; i++) {
        let code = text.codePointAt(i);
        if (code > 0xFFFF) {
          i++;
        } else if (code >= 0xD800 && code <= 0xDFFF) {
          code = 0xFFFD;	/* a lone surrogate */
        }
        if (code < 0x80) {
          bytes.push(code);
        } else if (code < 0x800) {
          bytes.push(0xC0 | (code >> 6), 0x80 | (code & 0x3F));
        } else if (code < 0x10000) {
          bytes.push(0xE0 | (code >> 12), 0x80 | ((code >> 6) & 0x3F), 0x80 | (code & 0x3F));
        } else {
          bytes.push(0xF0 | (code >> 18), 0x80 | ((code >> 12) & 0x3F), 0x80 | ((code >> 6) & 0x3F), 0x80 | (code & 0x3F));
        }
      }
      return new Uint8Array(bytes);
    }
    encodeInto(input, destination) {
      const text = String(input);
      let read = 0;
      let written = 0;
      for (const character of text) {
        const encoded = this.encode(character);
        if (written + encoded.length > destination.length) {
          break;
        }
        destination.set(encoded, written);
        written += encoded.length;
        read += character.length;
      }
      return { read, written };
    }
  }

  global.TextDecoder = TextDecoder;
  global.TextEncoder = TextEncoder;
})(globalThis);
