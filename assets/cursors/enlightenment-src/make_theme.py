#!/usr/bin/env python3
"""Builds the Enlightenment Xcursor theme package from the EFL v1.25.0 pointer images.

The E theme (data/elementary/themes/img, EFL v1.25.0, BSD-2-Clause) is an Edje
collection: one group per pointer shape, each a 32x32 canvas with an
"e.swallow.hotspot" swallow at fractional geometry. This script renders each
group's static first frame (the animated glow boxes and pulses are out of
scope) into standard single-image Xcursor files named after the CSS/X11 cursor
shape they stand for, plus pointer_glow.xcur — the runtime idle-glow asset the
compositor breathes under the cursor (see the package README for the full
group-to-shape map and the reasoning).

Pure stdlib: zlib to inflate the PNGs, hand-rolled unfilter, hand-rolled
9-slice (Edje image.border) scaling. No build step depends on this script; its
outputs are committed under assets/cursors/enlightenment/ and it is kept with
the source PNGs so the derivation stays auditable.

Usage: python3 make_theme.py <png-dir> <out-package-dir>
"""
import struct
import sys
import zlib
from pathlib import Path

PNG_MAGIC = b"\x89PNG\r\n\x1a\n"
XCUR_FILE_VERSION = 0x10000
XCUR_IMAGE = 0xFFFD0002
SIZE = 32  # every group renders on the 32x32 base


def die(msg):
    raise SystemExit(f"make_theme: {msg}")


# ── PNG decode (8-bit RGBA, non-interlaced — all six sources are) ────────────

def decode_png(path):
    data = Path(path).read_bytes()
    if data[:8] != PNG_MAGIC:
        die(f"{path}: not a PNG")
    pos, width, height, depth, ctype, interlace = 8, 0, 0, 0, 0, 0
    idat = bytearray()
    palette, trns = [], b""
    while pos < len(data):
        (length,) = struct.unpack_from(">I", data, pos)
        ctype_tag = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype_tag == b"IHDR":
            width, height, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
        elif ctype_tag == b"PLTE":
            palette = [tuple(body[i:i + 3]) for i in range(0, len(body), 3)]
        elif ctype_tag == b"tRNS":
            trns = body
        elif ctype_tag == b"IDAT":
            idat += body
        elif ctype_tag == b"IEND":
            break
    if depth != 8:
        die(f"{path}: bit depth {depth}, expected 8")
    if interlace:
        die(f"{path}: interlaced PNG not supported")
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(ctype)
    if channels is None:
        die(f"{path}: colour type {ctype} not supported")
    raw = zlib.decompress(bytes(idat))
    bpp = channels
    stride = width * bpp
    out = bytearray(height * stride)
    prev = bytearray(stride)
    pos = 0
    for y in range(height):
        if pos >= len(raw):
            die(f"{path}: truncated scanlines")
        f = raw[pos]
        pos += 1
        line = bytearray(raw[pos:pos + stride])
        pos += stride
        if len(line) != stride:
            die(f"{path}: truncated scanline")
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 0xFF
            elif f == 2:
                line[x] = (line[x] + b) & 0xFF
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 0xFF
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 0xFF
            elif f != 0:
                die(f"{path}: unknown filter {f}")
        out[y * stride:(y + 1) * stride] = line
        prev = line

    # Normalise to straight (un-premultiplied) RGBA.
    rgba = bytearray(width * height * 4)
    for i in range(width * height):
        if ctype == 6:
            rgba[i * 4:i * 4 + 4] = out[i * 4:i * 4 + 4]
        elif ctype == 2:
            rgba[i * 4:i * 4 + 3] = out[i * 3:i * 3 + 3]
            rgba[i * 4 + 3] = 255
        elif ctype == 0:
            g = out[i]
            rgba[i * 4:i * 4 + 3] = bytes((g, g, g))
            rgba[i * 4 + 3] = 255
        elif ctype == 4:
            g, a = out[i * 2], out[i * 2 + 1]
            rgba[i * 4:i * 4 + 3] = bytes((g, g, g))
            rgba[i * 4 + 3] = a
        elif ctype == 3:
            idx = out[i]
            r, g, b = palette[idx] if idx < len(palette) else (0, 0, 0)
            a = trns[idx] if idx < len(trns) else 255
            rgba[i * 4:i * 4 + 4] = bytes((r, g, b, a))
    return width, height, bytes(rgba)


def alpha_bbox(img):
    """(x0, y0, x1, y1) of the pixels with alpha > 0, inclusive; None when empty."""
    w, h, px = img
    box = None
    for y in range(h):
        for x in range(w):
            if px[(y * w + x) * 4 + 3]:
                box = (x, y, x, y) if box is None else (
                    min(box[0], x), min(box[1], y), max(box[2], x), max(box[3], y))
    return box


def inspect(img, name):
    w, h, _ = img
    box = alpha_bbox(img)
    print(f"{name}: {w}x{h} alpha bbox {box}")


# ── compositing ───────────────────────────────────────────────────────────────

def canvas():
    return [0.0] * (SIZE * SIZE * 4)  # straight RGBA floats


def blit_over(dst, src, x0, y0):
    """`src` (straight RGBA) over `dst` at (x0, y0), per the over operator."""
    sw, sh, spx = src
    for sy in range(sh):
        for sx in range(sw):
            sa = spx[(sy * sw + sx) * 4 + 3] / 255.0
            if sa <= 0:
                continue
            dx, dy = x0 + sx, y0 + sy
            if not (0 <= dx < SIZE and 0 <= dy < SIZE):
                continue
            di = (dy * SIZE + dx) * 4
            si = (sy * sw + sx) * 4
            da = dst[di + 3] / 255.0
            oa = sa + da * (1.0 - sa)
            if oa <= 0:
                continue
            for c in range(3):
                dst[di + c] = (spx[si + c] / 255.0 * sa + dst[di + c] / 255.0 * da * (1.0 - sa)) / oa * 255.0
            dst[di + 3] = oa * 255.0


def nine_slice(src, left, right, top, bottom, dx0, dy0, dw, dh):
    """Edje image.border: the borders stay 1:1, the interior stretches (bilinear)."""
    sw, sh, spx = src
    sx1, sy1 = sw - right, sh - bottom

    def sample(fx, fy):
        x = min(max(fx, 0.0), sw - 1.0)
        y = min(max(fy, 0.0), sh - 1.0)
        x0, y0 = int(x), int(y)
        x1, y1 = min(x0 + 1, sw - 1), min(y0 + 1, sh - 1)
        wx, wy = x - x0, y - y0
        px = []
        for c in range(4):
            p = (spx[(y0 * sw + x0) * 4 + c] * (1 - wx) * (1 - wy) +
                 spx[(y0 * sw + x1) * 4 + c] * wx * (1 - wy) +
                 spx[(y1 * sw + x0) * 4 + c] * (1 - wx) * wy +
                 spx[(y1 * sw + x1) * 4 + c] * wx * wy)
            px.append(p)
        return px

    def src_x(dx):
        if dx < left:
            return float(dx)
        if dx >= dw - right:
            return float(sx1 + (dx - (dw - right)))
        u = (dx - left) / max(1.0, float(dw - left - right))
        return left + u * max(1.0, float(sx1 - left))

    def src_y(dy):
        if dy < top:
            return float(dy)
        if dy >= dh - bottom:
            return float(sy1 + (dy - (dh - bottom)))
        v = (dy - top) / max(1.0, float(dh - top - bottom))
        return top + v * max(1.0, float(sy1 - top))

    stretched = [[sample(src_x(dx), src_y(dy)) for dx in range(dw)] for dy in range(dh)]
    w, h = dw, dh
    px = bytearray(w * h * 4)
    for y in range(h):
        for x in range(w):
            p = stretched[y][x]
            px[(y * w + x) * 4:(y * w + x) * 4 + 4] = bytes(min(255, max(0, round(c))) for c in p)
    return (w, h, bytes(px))


def resize_to(src, dw, dh):
    """Bilinear whole-image scale (straight RGBA)."""
    sw, sh, spx = src
    px = bytearray(dw * dh * 4)
    for dy in range(dh):
        fy = (dy + 0.5) * sh / dh - 0.5
        y0 = max(0, min(int(fy), sh - 1))
        y1 = min(y0 + 1, sh - 1)
        wy = max(0.0, min(fy - y0, 1.0))
        for dx in range(dw):
            fx = (dx + 0.5) * sw / dw - 0.5
            x0 = max(0, min(int(fx), sw - 1))
            x1 = min(x0 + 1, sw - 1)
            wx = max(0.0, min(fx - x0, 1.0))
            for c in range(4):
                v = (spx[(y0 * sw + x0) * 4 + c] * (1 - wx) * (1 - wy) +
                     spx[(y0 * sw + x1) * 4 + c] * wx * (1 - wy) +
                     spx[(y1 * sw + x0) * 4 + c] * (1 - wx) * wy +
                     spx[(y1 * sw + x1) * 4 + c] * wx * wy)
                px[(dy * dw + dx) * 4 + c] = min(255, max(0, round(v)))
    return (dw, dh, bytes(px))


def px_rect(rel_x0, rel_y0, rel_x1, rel_y1):
    """A part's rel rect on the 32 px base, as pixel bounds (lround, Edje-style)."""
    x0 = round(rel_x0 * SIZE)
    y0 = round(rel_y0 * SIZE)
    x1 = round(rel_x1 * SIZE)
    y1 = round(rel_y1 * SIZE)
    return x0, y0, max(x0 + 1, x1), max(y0 + 1, y1)


# ── the groups (pointer_v1.25.0.edc, static first frames) ────────────────────
# Every group inherits e/pointer/enlightenment/default/color: the pointer.png
# base over which pointer_glow.png sits at alpha 0 in the resting state, and the
# e.swallow.hotspot at rel (5/32, 5/32) — hotspot (5, 5) on the 32 px base. The
# per-group deltas below are the "box"/"add"/"shine" parts in their default
# (resting) state; the p1..p4 animations and the glow pulse are out of scope.

# rel rect of the mini_box_glow box per resize group (default state).
RESIZE_BOX = {
    "resize_br": (0.3, 0.3, 0.7, 0.7),
    "resize_tr": (0.3, 0.3, 0.7, 0.7),  # E's resting state (p1 is 0.3,0.0-1.0,0.7):
                                        # statically identical to resize_br, as in E
    "resize_tl": (0.6, 0.6, 1.0, 1.0),
    "resize_bl": (0.7, 0.3, 1.0, 0.7),
    "resize_b": (0.3, 0.3, 1.0, 0.7),
    "resize_t": (0.3, 0.6, 1.0, 1.0),
    "resize_l": (0.6, 0.3, 1.0, 1.0),
    "resize_r": (0.3, 0.3, 0.7, 1.0),
}
HAND_BOX = (0.5, 0.5, 1.0, 1.0)  # hand and move (move inherits hand)


def render_group(images, deltas, with_base=True):
    c = canvas()
    if with_base:
        # Every group that inherits default/color keeps the pointer.png base.
        # The entry group is standalone (no inherit): its base part is the bar.
        blit_over(c, images["pointer"], 0, 0)
    for kind, spec in deltas:
        if kind == "box":  # mini_box_glow, image.border 7 7 7 7
            x0, y0, x1, y1 = px_rect(*spec)
            box = nine_slice(images["mini_box_glow"], 7, 7, 7, 7, x0, y0, x1 - x0, y1 - y0)
            blit_over(c, box, x0, y0)
        elif kind == "add":  # add_glow_small, 21x21 (max) at the area's bottom-right
            area = px_rect(*spec)
            w = h = 21
            blit_over(c, resize_to(images["add_glow_small"], w, h), area[2] - w, area[3] - h)
        elif kind == "entry":
            bar_img, dot = images["pointer_entry_bar"], images["led_dot_white"]
            # base: the group rect offset (0, 2)..(-1, -3), min/max 15 wide, then the
            # bar (image.border 0 0 10 10) stretched to it; centred for the group.
            bx0, by0, bx1, by1 = 8, 2, 23, 30  # (32-15)//2, the 28 px tall area
            bar = nine_slice(bar_img, 0, 0, 0, 10, bx0, by0, bx1 - bx0, by1 - by0)
            blit_over(c, bar, bx0, by0)
            # shine: led_dot_white (max 27 27, aspect 1:1, aspect_preference VERTICAL
            # — the width follows the base's 28 px height) centred on the base part.
            dw = dh = min(27, by1 - by0)
            shine = resize_to(dot, dw, dh)
            cx = bx0 + (bx1 - bx0 - dw) // 2
            cy = by0 + (by1 - by0 - dh) // 2
            blit_over(c, shine, cx, cy)
    return bytes(round(v) for v in c)  # straight RGBA


# Shape files: name → (deltas, hotspot). Two file names may share a rendering
# (the loader tries the CSS name first, then the legacy X11 name; shipping both
# keeps Xcursor clients on the same look).
SHAPES = [
    ("default", [], (5, 5)),
    ("left_ptr", None, (5, 5)),          # alias of default
    ("nw-resize", [("box", RESIZE_BOX["resize_tl"])], (5, 5)),
    ("ne-resize", [("box", RESIZE_BOX["resize_tr"])], (5, 5)),
    ("se-resize", [("box", RESIZE_BOX["resize_br"])], (5, 5)),
    ("sw-resize", [("box", RESIZE_BOX["resize_bl"])], (5, 5)),
    ("n-resize", [("box", RESIZE_BOX["resize_t"])], (5, 5)),
    ("s-resize", [("box", RESIZE_BOX["resize_b"])], (5, 5)),
    ("w-resize", [("box", RESIZE_BOX["resize_l"])], (5, 5)),
    ("e-resize", [("box", RESIZE_BOX["resize_r"])], (5, 5)),
    ("hand2", [("box", HAND_BOX)], (5, 5)),
    ("pointer", None, (5, 5)),           # alias of hand2
    ("move", [("box", HAND_BOX)], (5, 5)),
    ("fleur", None, (5, 5)),             # alias of move
    ("copy", [("add", (0.3, 0.3, 1.0, 1.0))], (5, 5)),
    ("text", [("entry", None)], (16, 16)),
]
# The entry group stands alone: no pointer base under its bar.
NO_BASE = {"text"}


def write_xcursor(path, size, rgba, hot_x, hot_y, nominal=SIZE, delay=50):
    """One-image Xcursor file, exactly what parse_xcursor reads (and libXcursor)."""
    w = h = size
    blob = bytearray()
    blob += b"Xcur"  # the magic is the four bytes, not a little-endian word
    blob += struct.pack("<III", 16, XCUR_FILE_VERSION, 1)
    blob += struct.pack("<III", XCUR_IMAGE, nominal, 16 + 12)  # toc: type, nominal, pos
    # Image chunk header: size, type, subtype(nominal), version, w, h, xhot, yhot, delay.
    blob += struct.pack("<9I", 36, XCUR_IMAGE, nominal, 1, w, h, hot_x, hot_y, delay)
    for i in range(w * h):
        r, g, b, a = rgba[i * 4:i * 4 + 4]
        # Xcursor pixels are premultiplied ARGB8888 (the compositor reads them
        # as such); the PNG sources and the compositing above are straight.
        blob += struct.pack("<BBBB", min(255, b * a // 255), min(255, g * a // 255),
                            min(255, r * a // 255), a)
    Path(path).write_bytes(bytes(blob))


def main():
    if len(sys.argv) != 3:
        die("usage: make_theme.py <png-dir> <out-dir>")
    png_dir, out_dir = Path(sys.argv[1]), Path(sys.argv[2])
    names = ["pointer", "pointer_glow", "mini_box_glow", "add_glow_small",
             "pointer_entry_bar", "led_dot_white"]
    if len(sys.argv) == 4 and sys.argv[3] == "--inspect":
        for n in names:
            inspect(decode_png(png_dir / f"{n}.png"), n)
        return
    images = {n: decode_png(png_dir / f"{n}.png") for n in names}

    (out_dir / "cursors").mkdir(parents=True, exist_ok=True)
    rendered = {}
    for name, deltas, (hx, hy) in SHAPES:
        if deltas is None:  # alias: same rendering as the shape it follows
            base_name = {"left_ptr": "default", "pointer": "hand2", "fleur": "move"}[name]
            rgba = rendered[base_name]
        else:
            rgba = rendered[name] = render_group(images, deltas, with_base=name not in NO_BASE)
        write_xcursor(out_dir / "cursors" / name, SIZE, rgba, hx, hy)

    # The runtime idle-glow asset: pointer_glow.png as its own single-image
    # Xcursor file (the compositor reads it with the same hardened parser it
    # reads themes with; its hotspot is unused).
    write_xcursor(out_dir / "pointer_glow.xcur", SIZE, images["pointer_glow"][2], 5, 5)
    print(f"wrote {out_dir}")


if __name__ == "__main__":
    main()
