#!/usr/bin/python3
# Convert every PPM under the evidence tree to PNG (lossless, zlib filter 0), then
# byte-verify each PNG decodes to exactly the PPM's pixel payload. Prints one line per
# file; non-zero exit on any mismatch.
import pathlib
import struct
import sys
import zlib

def read_ppm(p):
    data = p.read_bytes()
    assert data[:2] == b'P6', p
    i = 2
    fields = []
    while len(fields) < 3:
        while data[i:i+1].isspace():
            i += 1
        if data[i:i+1] == b'#':
            while data[i:i+1] != b'\n':
                i += 1
            continue
        j = i
        while data[j:j+1].isdigit():
            j += 1
        fields.append(int(data[i:j]))
        i = j
    i += 1
    w, h, _ = fields
    return w, h, data[i:i + w * h * 3]

def png_encode(w, h, rgb):
    def chunk(t, d):
        c = t + d
        return struct.pack('>I', len(d)) + c + struct.pack('>I', zlib.crc32(c) & 0xffffffff)
    rows = b''.join(b'\x00' + rgb[r * w * 3:(r + 1) * w * 3] for r in range(h))
    return (b'\x89PNG\r\n\x1a\n'
            + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(rows, 6))
            + chunk(b'IEND', b''))

def png_decode(png):
    assert png[:8] == b'\x89PNG\r\n\x1a\n'
    i, w, h, idat = 8, 0, 0, b''
    while i < len(png):
        ln, = struct.unpack_from('>I', png, i)
        typ = png[i+4:i+8]
        d = png[i+8:i+8+ln]
        if typ == b'IHDR':
            w, h, depth, ctype = struct.unpack_from('>IIBB', d)
            assert depth == 8 and ctype == 2
        elif typ == b'IDAT':
            idat += d
        i += 12 + ln
    raw = zlib.decompress(idat)
    stride = w * 3 + 1
    out = bytearray()
    for r in range(h):
        row = raw[r * stride:(r + 1) * stride]
        assert row[0] == 0, 'filter must be 0'
        out += row[1:]
    return w, h, bytes(out)

bad = 0
for p in sorted(pathlib.Path(sys.argv[1]).rglob('*.ppm')):
    w, h, rgb = read_ppm(p)
    png = p.with_suffix('.png')
    png.write_bytes(png_encode(w, h, rgb))
    vw, vh, vrgb = png_decode(png.read_bytes())
    ok = (vw, vh, vrgb) == (w, h, rgb)
    if not ok:
        bad += 1
    print(f"{'OK ' if ok else 'BAD'} {png.name} {vw}x{vh} {png.stat().st_size//1024} KiB")
sys.exit(1 if bad else 0)
