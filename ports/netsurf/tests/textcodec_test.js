// polyfill-qos.js's TextDecoder/TextEncoder against Node's own
const fs = require('fs');
const source = fs.readFileSync(process.argv[2], 'utf8');
const section = source.slice(source.indexOf('/* TextEncoder and TextDecoder'));
const fake = {};
new Function('globalThis', section)(fake);
const Mine = fake.TextDecoder, MineE = fake.TextEncoder;
let failures = 0, checks = 0;
function same(name, a, b) {
  checks++;
  if (JSON.stringify(a) !== JSON.stringify(b)) { failures++; if (failures < 10) console.log('FAIL', name, JSON.stringify(a), JSON.stringify(b)); }
}
function run(fn) { try { return fn(); } catch (e) { return 'threw ' + e.constructor.name; } }
const cases = [[], [0x41], [0xEF,0xBB,0xBF,0x41], [0xC0,0x80], [0xE0,0x80,0x80], [0xED,0xA0,0x80], [0xF4,0x90,0x80,0x80], [0xF0,0x9F,0x98], [0xE2,0x82], [0xFF], [0xC3], [0xE2,0x28,0xA1], [0xF0,0x28,0x8C,0xBC], [0xC3,0xA9,0xE2,0x9C,0x93,0xF0,0x9F,0x98,0x80]];
let seed = 1; const rand = () => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) / 0x7fffffff;
for (let n = 0; n < 2000; n++) { const len = Math.floor(rand() * 12); const a = []; for (let i = 0; i < len; i++) a.push(rand() < 0.5 ? Math.floor(rand() * 256) : [0x80, 0xBF, 0xC2, 0xE0, 0xED, 0xF0, 0xF4, 0xEF, 0xBB, 0x9F][Math.floor(rand()*10)]); cases.push(a); }
for (const c of cases) {
  const bytes = new Uint8Array(c);
  same('decode ' + c, run(() => new Mine().decode(bytes)), run(() => new TextDecoder().decode(bytes)));
  same('fatal ' + c, run(() => new Mine('utf-8', {fatal: true}).decode(bytes)), run(() => new TextDecoder('utf-8', {fatal: true}).decode(bytes)));
  same('ignoreBOM ' + c, run(() => new Mine('utf-8', {ignoreBOM: true}).decode(bytes)), run(() => new TextDecoder('utf-8', {ignoreBOM: true}).decode(bytes)));
  for (let cut = 0; cut <= c.length; cut++) {
    const m = new Mine(), n = new TextDecoder();
    same('stream ' + c + ' @' + cut,
      run(() => m.decode(bytes.subarray(0, cut), {stream: true}) + m.decode(bytes.subarray(cut))),
      run(() => n.decode(bytes.subarray(0, cut), {stream: true}) + n.decode(bytes.subarray(cut))));
  }
}
for (const s of ['', 'abc', 'h\u00e9llo \u2713', '\ud83d\ude00', 'lone \ud800 x', 'end \udc00']) {
  same('encode ' + JSON.stringify(s), Array.from(new MineE().encode(s)), Array.from(new TextEncoder().encode(s)));
  const a = new Uint8Array(5), b = new Uint8Array(5);
  same('encodeInto ' + JSON.stringify(s), [new MineE().encodeInto(s, a), Array.from(a)], [new TextEncoder().encodeInto(s, b), Array.from(b)]);
}
same('label', run(() => new Mine('latin1')), 'threw RangeError');
console.log(failures === 0 ? 'SAME ' + checks : failures + ' of ' + checks + ' differ');
