#!/usr/bin/env python3
# make_parts.py ACID2_HTML OUT_DIR: one page per line of Acid2's face (the
# same style sheet, only that part inside .picture), without the intro and
# with #top at the top (where scrolling to #top puts it), so each failure
# can be tied to its rules. bbox.py measures the runs of a colour in a
# screenshot.
import os, re, sys

src = open(sys.argv[1]).read().split('\n')
out_dir = sys.argv[2]
os.makedirs(out_dir, exist_ok=True)
start = [i for i, l in enumerate(src) if '<div class="picture">' in l][0]
end = [i for i, l in enumerate(src) if l.strip() == '</div>' and i > start][-1]
children = src[start + 1:end]
parts = {'scalp': [0], 'line2': [1], 'forehead': [2], 'eyes': [3], 'nose': [4],
         'empty': [5], 'smile': [6], 'chin': [7], 'parser': [8],
         'table': list(range(9, 15)), 'imgheight': [15]}
for name, lines in parts.items():
    page = '\n'.join(src[:start + 1] + [children[i] for i in lines] + src[end:])
    page = re.sub(r'  <div class="intro">.*?</div>\n', '', page, flags=re.S)
    page = page.replace('  </style>', '   #top { margin-top: 0; }\n  </style>', 1)
    open(os.path.join(out_dir, name + '.html'), 'w').write(page)
