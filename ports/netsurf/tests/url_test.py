# The URL parser against the web-platform-tests' URL data: url_test.py
# PROGRAM DATA_DIR (urltestdata.json, setters_tests.json from wpt/url/resources);
# PROGRAM is url_host_test.cpp built. Prints the failures and a count.
import json, subprocess, sys

program, data = sys.argv[1], sys.argv[2]
FIELDS = ['href', 'origin', 'protocol', 'username', 'password', 'host', 'hostname', 'port', 'pathname', 'search', 'hash']

def hexed(text):
    return text.encode('utf-8', 'surrogatepass').hex()

def run(lines):
    out = subprocess.run([program], input='\n'.join(lines) + '\n', capture_output=True, text=True, timeout=60)
    return out.stdout.split('\n')

def unpack(line):
    if line == 'FAILURE':
        return None
    return dict(zip(FIELDS, (bytes.fromhex(f).decode('utf-8', 'replace') for f in line.split('\t'))))

cases = [c for c in json.load(open(data + '/urltestdata.json')) if isinstance(c, dict)]
results = run(['P\t%s\t%s' % (hexed(c['input']), '-' if c['base'] is None else hexed(c['base'])) for c in cases])
failed = 0
for case, line in zip(cases, results):
    got = unpack(line)
    if case.get('failure'):
        if got is not None:
            failed += 1
            print('PARSE should fail: %r base %r -> %r' % (case['input'], case['base'], got['href']))
        continue
    if got is None:
        failed += 1
        print('PARSE failed: %r base %r, wanted %r' % (case['input'], case['base'], case['href']))
        continue
    wrong = ['%s %r (wanted %r)' % (f, got[f], case[f]) for f in FIELDS if f in case and got[f] != case[f]]
    if wrong:
        failed += 1
        print('PARSE %r base %r: %s' % (case['input'], case['base'], '; '.join(wrong)))
print('parsing: %d cases, %d failed' % (len(cases), failed))

setters = json.load(open(data + '/setters_tests.json'))
lines, wanted = [], []
for setter, tests in setters.items():
    if setter == 'comment':
        continue
    for t in tests:
        lines.append('S\t%s\t%s\t%s' % (hexed(t['href']), hexed(setter), hexed(t['new_value'])))
        wanted.append((setter, t))
failed_setters = 0
for (setter, t), line in zip(wanted, run(lines)):
    got = unpack(line)
    wrong = ['%s %r (wanted %r)' % (f, got[f], v) for f, v in t['expected'].items() if got is None or got[f] != v]
    if wrong:
        failed_setters += 1
        print('SET %s %r on %r: %s' % (setter, t['new_value'], t['href'], '; '.join(wrong)))
print('setters: %d cases, %d failed' % (len(wanted), failed_setters))
