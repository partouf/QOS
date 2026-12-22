#!/usr/bin/env python3
"""Checks a screenshot of background_size_test.html (NetSurf's page area
starting at y TOP): red where each box's background image is, white
around it. background_size_check.py SHOT.png [TOP]"""
import subprocess
import sys

shot = sys.argv[1]
top = int(sys.argv[2]) if len(sys.argv) > 2 else 30

# (name, x, y, red?): page coordinates
points = [
    ('a in', 185, 90, True), ('a left of', 170, 90, False), ('a above', 185, 80, False),
    ('b corner', 221, 1, True), ('b far corner', 418, 98, True),
    ('c in', 490, 50, True), ('c right of', 560, 50, False),
    ('d in', 180, 170, True), ('d right edge out', 195, 170, False), ('d above', 180, 155, False),
    ('e in', 370, 200, True), ('e out', 310, 160, False),
    ('f in', 480, 150, True), ('f left of', 465, 150, False), ('f above', 480, 125, False),
]


def color(x, y):
    out = subprocess.run(['convert', shot, '-format', '%%[pixel:p{%d,%d}]' % (x, y + top), 'info:-'],
                         capture_output=True, text=True).stdout
    return out


failed = 0
for name, x, y, want_red in points:
    c = color(x, y)
    is_red = 'red' in c or c.startswith('srgb(255,0,0)') or c.startswith('srgb(254')
    ok = is_red == want_red
    failed += not ok
    print(('ok   ' if ok else 'FAIL ') + name, c.strip())
print('%d of %d failed' % (failed, len(points)))
sys.exit(1 if failed else 0)
