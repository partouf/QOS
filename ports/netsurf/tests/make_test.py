# Usage: uvx --with beautifulsoup4 python make_test.py check.js sel_test.html;
# open sel_test.html in NetSurf with -v: its log has SELDONE and any SELFAIL
# Makes sel_test.html: selectors with the elements soupsieve (BeautifulSoup's
# selector engine) finds, checked in NetSurf by querySelectorAll
import json, sys
from bs4 import BeautifulSoup

FIXTURE = '''<body id=body>
<div id=a1 class="c1 c2 k"><span id=s1 class=s2>x</span><p id=p1>p</p><span id=s3></span></div>
<div id=a2 class=c1 data-x="a b" lang=en-GB><h2 id=h2a>t</h2><p id=p2 class=k></p><p id=p3></p><span id=s4 class=s2></span></div>
<div id=a3 data-x="A"><h3 id=h3a></h3><p id=p4>only</p></div>
<ul id=list1 class=k><li id=l1 class=k></li><li id=l2></li><li id=l3 class=k></li><li id=l4 class=k></li><li id=l5></li></ul>
<a id=link1 href="http://example.com/pic.png">x</a><a id=link2>no href</a>
<form id=f1><input id=i1 type=checkbox checked><input id=i2 type=radio><input id=i3 disabled required><textarea id=t1></textarea><textarea id=t2 readonly></textarea></form>
<div id=e1></div><div id=e2><!-- c --></div><div id="a:b" class="123"></div><div id=q data-x='"q"'></div>
<h1 id=x>no</h1><script id=sc></script>
</body>'''

SELECTORS = r'''
*
div
DIV
#a1
.c1
.c1.c2
div.c1
p > span
div span
div > span
h2 + p
h2 ~ p
h2 ~ span
p + span
[data-x]
[data-x="a b"]
[data-x='a b']
[data-x~=b]
[data-x~="a b"]
[lang|=en]
[lang|=en-GB]
[href^=http]
[href$=".png"]
[href*=exa]
[data-x="a" i]
[data-x=a i]
[DATA-X]
:first-child
li:last-child
li:nth-child(2n+1)
li:nth-child(odd)
li:nth-child(even)
li:nth-child(-n+2)
li:nth-child( 3 )
li:nth-child(n+4)
li:nth-child(0n+2)
li:nth-last-child(1)
li:nth-last-child(2n)
span:nth-of-type(2)
span:nth-last-of-type(1)
p:first-of-type
p:last-of-type
:only-child
p:only-of-type
:empty
:root
html
body > *
:not(div)
div:not(.c1, #a3)
div:not(:has(*))
:is(h2, h3)
:where(ul) > li
div:has(> span)
div:has(span.s2)
div:has(+ ul)
h2:has(~ span)
li:nth-child(odd of .k)
li:nth-last-child(1 of .k)
input:checked
input:disabled
input:enabled
a:link
a:any-link
input:required
input:optional
textarea:read-write
textarea:read-only
.\31 23
#a\:b
[data-x="\"q\""]
ul li + li
ul li ~ li
div > p ~ span
a, p
h2, h2, #h2a
div :first-child
body>div>p+p
li:not(:first-child):not(:last-child)
:is(div, ul) > :is(.k, h2)
*:not(li)
'''.strip('\n').split('\n')

HEAD = '<!doctype html><html id=html><head id=head><meta id=m charset=utf-8></head>'
soup = BeautifulSoup(HEAD + FIXTURE + '</html>', 'html.parser')
checks = []
for s in SELECTORS:
    found = [e.get('id', '?' + e.name) for e in soup.select(s)]
    checks.append([s, found])
scoped = []
for root, s in [('list1', ':scope > li'), ('list1', 'ul li'), ('list1', 'div li'), ('a2', ':scope > *'), ('a1', '.k'), ('a2', 'div p')]:
    r = soup.find(id=root)
    scoped.append([root, s, [e.get('id') for e in r.select(s)]])

page = HEAD + FIXTURE.replace('<script id=sc></script>\n</body>', '')
page += '<script id=sc>\nconst checks = ' + json.dumps(checks) + ';\nconst scoped = ' + json.dumps(scoped) + ';\n'
page += open(sys.argv[1]).read() + '</script>\n</body></html>\n'
open(sys.argv[2], 'w').write(page)
