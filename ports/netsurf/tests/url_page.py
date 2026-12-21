# Makes url_test.html: the web-platform-tests' URL cases (urltestdata.json,
# setters_tests.json) through the URL API in the browser, and
# URLSearchParams checks. url_page.py DATA_DIR > url_test.html
import json, sys
data = sys.argv[1]
cases = [c for c in json.load(open(data + '/urltestdata.json')) if isinstance(c, dict)]
setters = {k: v for k, v in json.load(open(data + '/setters_tests.json')).items() if k != 'comment'}
page = '''<!doctype html><meta charset=utf-8><h1 id=x>no</h1><script>
var cases = %s, setters = %s;
var FIELDS = ['href', 'origin', 'protocol', 'username', 'password', 'host', 'hostname', 'port', 'pathname', 'search', 'hash'];
var failures = [], count = 0;
cases.forEach(function (c) {
  count++;
  var url = null, error = null;
  try { url = c.base === null ? new URL(c.input) : new URL(c.input, c.base); } catch (e) { error = e; }
  if (c.failure) {
    if (url !== null) failures.push('should fail: ' + JSON.stringify(c.input) + ' -> ' + url.href);
    else if (!(error instanceof TypeError)) failures.push('not a TypeError: ' + JSON.stringify(c.input) + ' ' + error);
    if (URL.canParse(c.input, c.base === null ? undefined : c.base)) failures.push('canParse: ' + JSON.stringify(c.input));
    return;
  }
  if (url === null) { failures.push('failed: ' + JSON.stringify(c.input) + ' ' + error); return; }
  var wrong = FIELDS.filter(function (f) { return f in c && url[f] !== c[f]; });
  if (wrong.length) failures.push(JSON.stringify(c.input) + ': ' + wrong.map(function (f) { return f + ' ' + JSON.stringify(url[f]) + ' wanted ' + JSON.stringify(c[f]); }).join('; '));
});
Object.keys(setters).forEach(function (setter) {
  setters[setter].forEach(function (t) {
    count++;
    var url = new URL(t.href);
    url[setter] = t.new_value;
    var wrong = Object.keys(t.expected).filter(function (f) { return url[f] !== t.expected[f]; });
    if (wrong.length) failures.push('set ' + setter + ' ' + JSON.stringify(t.new_value) + ' on ' + t.href + ': ' + wrong.map(function (f) { return f + ' ' + JSON.stringify(url[f]); }).join('; '));
  });
});
function check(name, got, wanted) { count++; if (JSON.stringify(got) !== JSON.stringify(wanted)) failures.push(name + ' got ' + JSON.stringify(got) + ' wanted ' + JSON.stringify(wanted)); }
var p = new URLSearchParams('?a=1&b=2&a=3&c=%%20x+y&d');
check('params', [p.get('a'), p.getAll('a'), p.get('c'), p.get('d'), p.get('none'), p.has('a'), p.has('a', '3'), p.has('a', '4'), p.size, p.toString()], ['1', ['1', '3'], ' x y', '', null, true, true, false, 5, 'a=1&b=2&a=3&c=+x+y&d=']);
p.append('e', 'é&='); p.delete('a', '1'); p.set('b', 'B'); p.sort();
check('params changed', [...p], [['a', '3'], ['b', 'B'], ['c', ' x y'], ['d', ''], ['e', 'é&=']]);
check('params serialized', p.toString(), 'a=3&b=B&c=+x+y&d=&e=%%C3%%A9%%26%%3D');
check('params from pairs', new URLSearchParams([['x', '1'], ['y', 2]]).toString(), 'x=1&y=2');
check('params from record', new URLSearchParams({x: '1', y: 'z'}).toString(), 'x=1&y=z');
check('params from params', new URLSearchParams(new URLSearchParams('q=1')).toString(), 'q=1');
var bad = 'no'; try { new URLSearchParams([['x']]); } catch (e) { bad = e.name; } check('bad pair', bad, 'TypeError');
var u = new URL('https://h/p?x=1#f');
u.searchParams.append('y', '2'); check('linked', u.href, 'https://h/p?x=1&y=2#f');
u.search = '?z=3'; check('linked back', [...u.searchParams], [['z', '3']]);
u.searchParams.delete('z'); check('linked empty', u.href, 'https://h/p#f');
check('same params', u.searchParams === u.searchParams, true);
var keys = [], seen = []; new URLSearchParams('a=1&b=2').forEach(function (v, k, o) { seen.push(k + v); });
check('forEach', seen, ['a1', 'b2']);
check('iterators', [[...new URLSearchParams('a=1').keys()], [...new URLSearchParams('a=1').values()], Object.prototype.toString.call(new URLSearchParams().entries())], [['a'], ['1'], '[object URLSearchParams Iterator]']);
check('json', JSON.stringify({u: new URL('http://x/')}), '{"u":"http://x/"}');
check('parse', [URL.parse('nope') === null, URL.parse('/a', 'http://h/b').href, URL.canParse('http://x'), String(new URL('HTTP://X/../y'))], [true, 'http://h/a', true, 'http://x/y']);
var call = 'no'; try { URL('http://x'); } catch (e) { call = e.name; } check('without new', call, 'TypeError');
check('instanceof', [new URL('http://x') instanceof URL, new URLSearchParams() instanceof URLSearchParams], [true, true]);
failures.slice(0, 40).forEach(function (f) { console.log('URLFAIL ' + f); });
console.log('URLDONE checks ' + count + ' failed ' + failures.length);
document.getElementById('x').textContent = 'checks ' + count + ' failed ' + failures.length;
</script>''' % (json.dumps(cases), json.dumps(setters))
sys.stdout.write(page)
