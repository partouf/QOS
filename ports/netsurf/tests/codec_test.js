// Makes codec_test.html: TextDecoder and TextEncoder cases with the results
// of Node's own, which NetSurf's (dukky_encoding.cpp) must match.
// node codec_test.js > codec_test.html
const cases = [[], [0x41], [0xEF,0xBB,0xBF,0x41], [0xEF,0xBB,0xBF], [0xC0,0x80], [0xE0,0x80,0x80], [0xED,0xA0,0x80], [0xF4,0x90,0x80,0x80], [0xF0,0x9F,0x98], [0xE2,0x82], [0xFF], [0xC3], [0xE2,0x28,0xA1], [0xF0,0x28,0x8C,0xBC], [0xC3,0xA9,0xE2,0x9C,0x93,0xF0,0x9F,0x98,0x80]];
let seed = 7; const rand = () => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) / 0x7fffffff;
for (let n = 0; n < 400; n++) { const len = Math.floor(rand() * 10); const a = []; for (let i = 0; i < len; i++) a.push(rand() < 0.5 ? Math.floor(rand() * 256) : [0x80, 0xBF, 0xC2, 0xE0, 0xED, 0xF0, 0xF4, 0xEF, 0xBB, 0x9F][Math.floor(rand()*10)]); cases.push(a); }
function run(fn) { try { return fn(); } catch (e) { return 'threw ' + e.constructor.name; } }
const decodes = cases.map(c => {
  const bytes = new Uint8Array(c);
  const streams = [];
  for (let cut = 0; cut <= c.length; cut++) {
    const d = new TextDecoder();
    streams.push(run(() => d.decode(bytes.subarray(0, cut), {stream: true}) + d.decode(bytes.subarray(cut))));
  }
  return [c, run(() => new TextDecoder().decode(bytes)), run(() => new TextDecoder('utf-8', {fatal: true}).decode(bytes)),
    run(() => new TextDecoder('utf-8', {ignoreBOM: true}).decode(bytes)), streams];
});
const strings = ['', 'abc', 'h\u00e9llo \u2713', '\ud83d\ude00', 'lone \ud800 x', 'end \udc00', 'a\u0000b'];
const encodes = strings.map(s => {
  const a = new Uint8Array(5);
  const r = new TextEncoder().encodeInto(s, a);
  return [s, Array.from(new TextEncoder().encode(s)), [r.read, r.written, Array.from(a)]];
});
const page = `<!doctype html><meta charset=utf-8><h1 id=x>no</h1><script>
var decodes = ${JSON.stringify(decodes)}, encodes = ${JSON.stringify(encodes)};
var failures = [], checks = 0;
function run(fn) { try { return fn(); } catch (e) { return 'threw ' + e.constructor.name; } }
function same(name, got, wanted) { checks++; if (JSON.stringify(got) !== JSON.stringify(wanted)) failures.push(name + ' got ' + JSON.stringify(got) + ' wanted ' + JSON.stringify(wanted)); }
/* one decoder of each kind: a decode() that isn't a stream's starts over */
var plain = new TextDecoder(), fatal = new TextDecoder('utf-8', {fatal: true}), ignoring = new TextDecoder('utf-8', {ignoreBOM: true});
decodes.forEach(function (d) {
  var bytes = new Uint8Array(d[0]);
  same('decode ' + d[0], run(function () { return plain.decode(bytes); }), d[1]);
  same('fatal ' + d[0], run(function () { return fatal.decode(bytes); }), d[2]);
  same('ignoreBOM ' + d[0], run(function () { return ignoring.decode(bytes); }), d[3]);
  d[4].forEach(function (wanted, cut) {
    var t = plain;
    same('stream ' + d[0] + ' @' + cut, run(function () { return t.decode(bytes.subarray(0, cut), {stream: true}) + t.decode(bytes.subarray(cut)); }), wanted);
  });
});
var encoder = new TextEncoder();
encodes.forEach(function (e) {
  same('encode ' + JSON.stringify(e[0]), Array.from(encoder.encode(e[0])), e[1]);
  var a = new Uint8Array(5), r = encoder.encodeInto(e[0], a);
  same('encodeInto ' + JSON.stringify(e[0]), [r.read, r.written, Array.from(a)], e[2]);
});
same('label', run(function () { return new TextDecoder('latin1'); }), 'threw RangeError');
same('labels', [new TextDecoder(' UTF8 ').encoding, new TextDecoder().fatal, new TextDecoder('utf-8', {fatal: 1}).fatal, new TextEncoder().encoding], ['utf-8', false, true, 'utf-8']);
same('dataview', new TextDecoder().decode(new DataView(new Uint8Array([0x61, 0xC3, 0xA9, 0x62]).buffer, 1, 2)), '\\u00e9');
same('uint8array', [new TextEncoder().encode('x') instanceof Uint8Array, Object.prototype.toString.call(new TextEncoder().encode(''))], [true, '[object Uint8Array]']);
failures.slice(0, 10).forEach(function (f) { console.log('CODECFAIL ' + f); });
console.log('CODECDONE checks ' + checks + ' failed ' + failures.length);
document.getElementById('x').textContent = 'checks ' + checks + ' failed ' + failures.length;
</script>`;
process.stdout.write(page);
