#!/usr/bin/env python3
import sys, subprocess
# bbox.py IMAGE R,G,B: the boxes of runs of that colour, row by row
# (rows with the same span merged), in content coordinates (y - 30)
img, colour = sys.argv[1], tuple(int(v) for v in sys.argv[2].split(','))
w, h = 1280, 768
raw = subprocess.run(['convert', img, '-depth', '8', 'rgb:-'], capture_output=True).stdout
rows = []
for y in range(30, h):
    spans = []
    x = 0
    while x < w:
        i = (y * w + x) * 3
        if tuple(raw[i:i+3]) == colour:
            s = x
            while x < w and tuple(raw[(y*w+x)*3:(y*w+x)*3+3]) == colour: x += 1
            spans.append((s, x))
        else:
            x += 1
    rows.append((y - 30, tuple(spans)))
prev = None
for y, spans in rows:
    if spans != (prev[1] if prev else None):
        if spans: print(f"y={y}: " + " ".join(f"x {a}-{b} (w {b-a})" for a, b in spans))
        elif prev and prev[1]: print(f"y={y}: -")
    prev = (y, spans)
