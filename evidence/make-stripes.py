#!/usr/bin/python3
# A 3200x1800 PPM of 8-px vertical black/white stripes: high-frequency content behind
# the topbar, so the seat probe tells blur (stripes smear to grey) from plain alpha.
import sys
w, h, period = 3200, 1800, 8
out = bytearray()
for y in range(h):
    row = bytearray()
    for x in range(w):
        v = 255 if (x // (period // 2)) % 2 == 0 else 0
        row += bytes((v, v, v))
    out += row
with open(sys.argv[1], "wb") as f:
    f.write(b"P6\n%d %d\n255\n" % (w, h) + bytes(out))
