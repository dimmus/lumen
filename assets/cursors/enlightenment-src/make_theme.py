#!/usr/bin/env python3
"""Build the bundled Enlightenment Xcursor theme from the source PNGs.

The static arrow, text, and runtime idle glow keep the EFL v1.25.0 artwork.
Action frames sample the desktop pointer.edc geometry and transitions at EFL
commit 7e1359b1. See the package README for sources, notices, and the shape map.

Pure stdlib: zlib to inflate the PNGs, hand-rolled unfilter and scaling.
No build step depends on this script; its outputs are checked in.

Usage: python3 -I make_theme.py <png-dir> <out-package-dir>
"""
import math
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


# ── PNG decode (8-bit, non-interlaced) ──────────────────────────────────────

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
    """Snap a positive Edje relative rectangle to half-open pixel bounds."""
    return tuple(int(edge * SIZE) for edge in (rel_x0, rel_y0, rel_x1, rel_y1))


# Desktop pointer.edc (EFL 7e1359b1): resize default → p1 → default, hand
# default → p1 → p2 → p3 → p4 → default, and plus default → faded → default.
# Coordinates are rel1 and rel2. Most resize groups share the same p1 bounds.
RESIZE_BOX = {
    "nw-resize": (0.6, 0.6, 1.0, 1.0),  # resize_tl
    "ne-resize": (0.3, 0.3, 0.7, 0.7),  # resize_tr
    "se-resize": (0.3, 0.3, 0.7, 0.7),  # resize_br
    "sw-resize": (0.7, 0.3, 1.0, 0.7),  # resize_bl
    "n-resize": (0.3, 0.6, 1.0, 1.0),   # resize_t
    "s-resize": (0.3, 0.3, 1.0, 0.7),   # resize_b
    "w-resize": (0.6, 0.3, 1.0, 1.0),   # resize_l
    "e-resize": (0.3, 0.3, 0.7, 1.0),   # resize_r
}
RESIZE_GROWN = (0.3, 0.3, 1.0, 1.0)
RESIZE_NE_GROWN = (0.3, 0.0, 1.0, 0.7)
HAND_BOXES = (
    (0.5, 0.5, 1.0, 1.0),
    (0.5, 0.2, 1.0, 0.7),
    (0.0, 0.5, 0.5, 1.0),
    (0.2, 0.2, 0.7, 0.7),
    (0.3, 0.5, 0.8, 1.0),
)
MANIPULATOR = (51, 153, 255, 192)  # /fg/normal/pointer/manipulator, default palette
LEG_MS = 500
SAMPLES_PER_LEG = 15
ACTION_HOTSPOT = (5, 5)


def sample_cycle(states):
    """Yield the eased state at each frame start and the delay to its successor."""
    boundaries = [round(i * LEG_MS / SAMPLES_PER_LEG) for i in range(SAMPLES_PER_LEG + 1)]
    for i, start in enumerate(states):
        end = states[(i + 1) % len(states)]
        for t, next_t in zip(boundaries, boundaries[1:]):
            mix = (1 - math.cos(math.pi * t / LEG_MS)) / 2
            state = tuple(a + (b - a) * mix for a, b in zip(start, end))
            yield state, next_t - t


def render_arrow(arrow, overlay=None, x=0, y=0):
    c = canvas()
    blit_over(c, arrow, 0, 0)
    if overlay is not None:
        blit_over(c, overlay, x, y)
    return bytes(round(v) for v in c)


def box_frames(arrow, states):
    for bounds, delay in sample_cycle(states):
        x0, y0, x1, y1 = px_rect(*bounds)
        w, h = x1 - x0, y1 - y0
        box = (w, h, bytes(MANIPULATOR) * (w * h))
        yield render_arrow(arrow, box, x0, y0), delay


def plus_frames(arrow, source):
    x0, y0, x1, y1 = px_rect(40 / 128, 40 / 128, 76 / 128, 76 / 128)
    w, h, mask = resize_to(source, x1 - x0, y1 - y0)
    # The source is a white glyph: use only its coverage so transparent texels
    # do not darken the edges of the tinted sprite. Faded applies half opacity.
    r, g, b, full_alpha = MANIPULATOR
    for (alpha,), delay in sample_cycle(((full_alpha,), (full_alpha // 2,))):
        pixels = b"".join(bytes((r, g, b, coverage * int(alpha) // 255))
                          for coverage in mask[3::4])
        yield render_arrow(arrow, (w, h, pixels), x0, y0), delay


def render_entry(images):
    c = canvas()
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
    return bytes(round(v) for v in c)


def encode_xcursor(size, frames, hot_x, hot_y, nominal=SIZE):
    """Pack image chunks in playback order, all at the same nominal size."""
    frames = list(frames)
    chunk_size = 36 + size * size * 4
    first_pos = 16 + 12 * len(frames)
    blob = bytearray(b"Xcur")  # the magic is four bytes, not a little-endian word
    blob += struct.pack("<III", 16, XCUR_FILE_VERSION, len(frames))
    for i in range(len(frames)):
        blob += struct.pack("<III", XCUR_IMAGE, nominal, first_pos + i * chunk_size)
    for rgba, delay in frames:
        # Image chunk header: size, type, subtype(nominal), version, w, h, xhot, yhot, delay.
        blob += struct.pack("<9I", 36, XCUR_IMAGE, nominal, 1, size, size, hot_x, hot_y, delay)
        for r, g, b, a in struct.iter_unpack("<BBBB", rgba):
            # Xcursor is premultiplied ARGB8888; the rendering above is straight RGBA.
            blob += bytes((b * a // 255, g * a // 255, r * a // 255, a))
    return blob


def main():
    if len(sys.argv) != 3:
        die("usage: make_theme.py <png-dir> <out-dir>")
    png_dir, out_dir = Path(sys.argv[1]), Path(sys.argv[2])
    names = ["pointer", "pointer_glow", "pointer_plus", "pointer_entry_bar", "led_dot_white"]
    images = {n: decode_png(png_dir / f"{n}.png") for n in names}
    cursor_dir = out_dir / "cursors"
    cursor_dir.mkdir(parents=True, exist_ok=True)

    def write_shape(names, frames, hotspot=ACTION_HOTSPOT):
        data = encode_xcursor(SIZE, frames, *hotspot)
        for name in names:
            (cursor_dir / name).write_bytes(data)

    arrow = images["pointer"]
    write_shape(("default", "left_ptr"), [(render_arrow(arrow), 50)])
    write_shape(("text",), [(render_entry(images), 50)], (16, 16))
    for name, resting in RESIZE_BOX.items():
        grown = RESIZE_NE_GROWN if name == "ne-resize" else RESIZE_GROWN
        write_shape((name,), box_frames(arrow, (resting, grown)))
    # The desktop move group inherits hand unchanged; preserve all names.
    write_shape(("hand2", "pointer", "move", "fleur"), box_frames(arrow, HAND_BOXES))
    write_shape(("copy",), plus_frames(arrow, images["pointer_plus"]))

    # Static idle-glow image, not a shape; its hotspot is unused.
    (out_dir / "pointer_glow.xcur").write_bytes(
        encode_xcursor(SIZE, [(images["pointer_glow"][2], 50)], *ACTION_HOTSPOT))
    print(f"wrote {out_dir}")


if __name__ == "__main__":
    main()
