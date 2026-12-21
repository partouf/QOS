const out = [];
let failed = 0, passed = 0;
function ids(list) {
  return Array.prototype.map.call(list, e => e.id).filter(i => i !== 'x' && i !== 'sc');
}
function expect(what, got, wanted) {
  if (JSON.stringify(got) === JSON.stringify(wanted)) {
    passed++;
  } else {
    failed++;
    console.log('SELFAIL ' + what + ' got ' + JSON.stringify(got) + ' wanted ' + JSON.stringify(wanted));
  }
}
for (const [s, wanted] of checks) {
  try {
    expect(s, ids(document.querySelectorAll(s)), wanted.filter(i => i !== 'x' && i !== 'sc'));
  } catch (e) {
    expect(s, 'threw ' + e, wanted);
  }
}
for (const [root, s, wanted] of scoped) {
  try {
    expect(root + ' ' + s, ids(document.getElementById(root).querySelectorAll(s)), wanted);
  } catch (e) {
    expect(root + ' ' + s, 'threw ' + e, wanted);
  }
}
for (const s of ['', '[', 'div >', ':nosuch', '>', 'a,', '#1x', '[x=1]', 'a|b', ':lang(en)', '::nosuch', 'div::', ':nth-child(n+)', '.', 'p:not()']) {
  let r;
  try { document.querySelector(s); r = 'no error'; } catch (e) { r = e.name; }
  expect('error ' + JSON.stringify(s), r, 'SyntaxError');
}
try {
  const p1 = document.getElementById('p1');
  expect('first', document.querySelector('p').id, 'p1');
  expect('none', document.querySelector('blink'), null);
  expect('matches', [p1.matches('div > p'), p1.matches('#a2 p'), p1.matches(':scope'), p1.matches('p, h2')], [true, false, true, true]);
  expect('closest', [p1.closest('div').id, p1.closest('p').id, p1.closest('.c2').id, p1.closest('ul')], ['a1', 'p1', 'a1', null]);
  const all = document.querySelectorAll('li');
  expect('nodelist', [all.length, all.item(1).id, all.item(9), all instanceof NodeList, typeof all.forEach, [...all].length], [5, 'l2', null, true, 'function', 5]);
  const live = document.getElementsByClassName('k');
  const n0 = live.length;
  document.getElementById('l1').removeAttribute('class');
  expect('live', [n0, live.length, live[0].id, live.item(1).id], [6, 5, 'a1', 'p2']);
  expect('byclass scoped', ids(document.getElementById('list1').getElementsByClassName('k')), ['l3', 'l4']);
  expect('byclass two', ids(document.getElementsByClassName(' c2  c1 ')), ['a1']);
  expect('byclass none', document.getElementsByClassName('').length, 0);
  expect('fragment', (() => { const f = document.createDocumentFragment(); const d = document.createElement('div'); d.className = 'z'; f.append(d); return [f.querySelector('.z') === d, f.querySelectorAll('*').length]; })(), [true, 1]);
} catch (e) {
  failed++;
  console.log('SELFAIL threw ' + e + ' ' + e.stack);
}
const summary = 'SELDONE passed ' + passed + ' failed ' + failed;
console.log(summary);
document.getElementById('x').textContent = summary;
