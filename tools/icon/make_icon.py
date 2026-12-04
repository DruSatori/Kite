#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Druware
"""
@file make_icon.py
@brief The Net Negative icon: a globe in photographic negative (amber sea, violet land) with a red BeOS-style minus
slab, the negative of Web Positive's plus and a nod to BeOS's NetPositive. Authored once as geometry.

Writes, next to this script, netnegative.svg (a preview generated from the decoded HVIF), and replaces the
`resource vector_icon { ... };` block of ../../NetNegative.rdef in place.

The HVIF encoder and the strict decoder used for the round-trip check are carried over from NetPaste's
guest/icon/make_icon.py (ports of Haiku's FlatIconExporter / FlatIconImporter); only the model differs.

Usage: python3 tools/icon/make_icon.py [--preview out.png]
  --preview renders the decoded HVIF at 16, 32 and 64 px into one PNG. Standard library only; deterministic.
"""

import math
import os
import re
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
SVG_PATH = os.path.join(HERE, "netnegative.svg")
RDEF_PATH = os.path.join(HERE, "..", "..", "NetNegative.rdef")

# FlatIconFormat.h
STYLE_SOLID, STYLE_GRADIENT, STYLE_SOLID_NO_ALPHA, STYLE_GRAY, STYLE_GRAY_NO_ALPHA = 1, 2, 3, 4, 5
SHAPE_PATH_SOURCE = 10
TRANSFORMER_STROKE = 23
GRADIENT_FLAG_TRANSFORM, GRADIENT_FLAG_NO_ALPHA, GRADIENT_FLAG_GRAYS = 1 << 1, 1 << 2, 1 << 4
PATH_FLAG_CLOSED, PATH_FLAG_USES_COMMANDS, PATH_FLAG_NO_CURVES = 1 << 1, 1 << 2, 1 << 3
CMD_HLINE, CMD_VLINE, CMD_LINE, CMD_CURVE = 0, 1, 2, 3
SHAPE_FLAG_LOD_SCALE, SHAPE_FLAG_HAS_TRANSFORMERS = 1 << 3, 1 << 4
GRADIENT_LINEAR = 0
ROUND_JOIN, ROUND_CAP = 2, 2  # agg::line_join_e / line_cap_e

# ---------------------------------------------------------------------------------------------------------------
# Coordinates as HVIF stores them (FlatIconFormat.cpp): integers in -32..95 in one byte, anything else in 15 bits
# with a step of 1/102. Every coordinate goes through quantize() so the model, the SVG and the HVIF agree exactly.


def quantize(c):
    """@brief The value read_coord() returns for @p c after write_coord()."""
    if c == int(c) and -32 <= c <= 95:
        return float(c)
    return round((c + 128.0) * 102.0) / 102.0 - 128.0


def write_coord(out, c):
    if c == int(c) and -32 <= c <= 95:
        out.append(int(c) + 32)
    else:
        v = round((c + 128.0) * 102.0)
        assert 0 <= v < 32768, c
        out += bytes(((v >> 8) | 0x80, v & 0xFF))


def float24(value):
    """@brief write_float_24(): 1 sign bit, 6 exponent bits (bias 32), 17 mantissa bits, big-endian bytes."""
    bits = struct.unpack("<I", struct.pack("<f", value))[0]
    sign, exponent, mantissa = bits >> 31, ((bits >> 23) & 0xFF) - 127, bits & 0x7FFFFF
    if exponent >= 32 or exponent < -32:
        return b"\0\0\0"
    v = (sign << 23) | ((exponent + 32) << 17) | (mantissa >> 6)
    return bytes(((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF))


def read_float24(b):
    v = (b[0] << 16) | (b[1] << 8) | b[2]
    if v == 0:
        return 0.0
    sign, exponent, mantissa = (v & 0x800000) >> 23, ((v & 0x7E0000) >> 17) - 32, (v & 0x01FFFF) << 6
    return struct.unpack("<f", struct.pack("<I", (sign << 31) | ((exponent + 127) << 23) | mantissa))[0]


def q24(value):
    return read_float24(float24(value))


# ---------------------------------------------------------------------------------------------------------------
# Model. A path is a list of (point, in, out) control triples plus a closed flag; a segment from node i to i+1 is
# the cubic point_i, out_i, in_(i+1), point_(i+1), as in Haiku's VectorPath. Styles are ("solid", rgba) or
# ("linear", matrix, [(offset 0..255, rgba)]); a gradient matrix (agg order sx, shy, shx, sy, tx, ty) maps
# gradient space (x from -64 to 64) to icon space, the 64x64 canvas.
# A shape is (style index, [path indices], stroke width or None, minimum LOD byte or None).



def qp(p):
    return (quantize(p[0]), quantize(p[1]))


def line(p0, p1):
    """@brief An open two-point path, for stroked shapes."""
    return [(qp(p0), qp(p0), qp(p0)), (qp(p1), qp(p1), qp(p1))], False


def ellipse(cx, cy, rx, ry):
    """@brief A closed four-node ellipse (cubic circle constant)."""
    k = 0.5523
    pts = [(cx, cy - ry, (cx - k * rx, cy - ry), (cx + k * rx, cy - ry)),
           (cx + rx, cy, (cx + rx, cy - k * ry), (cx + rx, cy + k * ry)),
           (cx, cy + ry, (cx + k * rx, cy + ry), (cx - k * rx, cy + ry)),
           (cx - rx, cy, (cx - rx, cy + k * ry), (cx - rx, cy - k * ry))]
    return [(qp((x, y)), qp(i), qp(o)) for x, y, i, o in pts], True


def blob(points):
    """@brief A closed Catmull-Rom spline through the canvas @p points."""
    n, nodes = len(points), []
    for i, p in enumerate(points):
        a, b = points[i - 1], points[(i + 1) % n]
        d = ((b[0] - a[0]) / 6, (b[1] - a[1]) / 6)
        nodes.append((qp(p), qp((p[0] - d[0], p[1] - d[1])), qp((p[0] + d[0], p[1] + d[1]))))
    return nodes, True


def linear(p0, p1, stops):
    dx, dy = p1[0] - p0[0], p1[1] - p0[1]
    s = math.hypot(dx, dy) / 128.0
    a = math.atan2(dy, dx)
    m = (s * math.cos(a), s * math.sin(a), -s * math.sin(a), s * math.cos(a), (p0[0] + p1[0]) / 2, (p0[1] + p1[1]) / 2)
    return ("linear", tuple(q24(v) for v in m), stops)


def rgba(hexcode, alpha=255):
    return (int(hexcode[0:2], 16), int(hexcode[2:4], 16), int(hexcode[4:6], 16), alpha)


def model():
    """@brief Back to front: floor shadow, globe (contour, amber sea), two violet continents, a soft specular
    highlight, then the minus slab (contour, dark side, red face, glint). Light from the top left, one dark navy
    contour 2.5 units outside every part, as Haiku's own icons. Highlight and glint are LOD shapes (from 21 px up).
    """
    def grad(p0, p1, stops):
        return linear(p0, p1, [(o, rgba(c)) for o, c in stops])

    styles = [
        ("solid", rgba("1C2230")),                                                     # 0 contour, dark navy
        grad((12, 10), (44, 52), [(0, "FFE2A8"), (110, "F5A030"), (255, "9A4206")]),   # 1 sea: negative of blue
        grad((12, 10), (44, 52), [(0, "D7A6FF"), (120, "8A3AE0"), (255, "3E0F78")]),   # 2 land: negative of green
        ("solid", rgba("FFFFFF", 110)),                                                # 3 specular highlight
        ("solid", rgba("7A0F06")),                                                     # 4 slab side
        grad((47, 45), (47, 56), [(0, "FF9A85"), (110, "E8321E"), (255, "B01A0C")]),   # 5 slab face
        ("solid", rgba("FFD6CC", 200)),                                                # 6 slab glint
        ("solid", rgba("010101", 90)),                                                 # 7 shadow
    ]

    shadow = ellipse(31, 57, 21, 4.5)
    globe = ellipse(28, 30, 22, 22)
    west = blob([(13, 17), (21, 12.5), (25, 18), (20, 25), (23.5, 33), (21, 44), (16.5, 39), (15, 30), (10, 24)])
    east = blob([(31, 14), (38, 12), (44.5, 17), (41, 22), (46.5, 28), (42, 38), (36, 43.5), (33, 35), (34, 27),
                 (29, 22)])
    shine = ellipse(19, 18, 7, 4.5)
    slab_top, slab_side = line((39, 49), (55, 49)), line((39, 51.5), (55, 51.5))
    glint = line((41, 46.5), (51, 46.5))

    paths = [shadow, globe, west, east, shine, slab_top, slab_side, glint]
    SHADOW, GLOBE, WEST, EAST, SHINE, TOP, SIDE, GLINT = range(len(paths))
    shapes = [  # (style, paths, stroke width, minimum LOD byte)
        (7, [SHADOW], None, None),
        (0, [GLOBE], 5, None),
        (1, [GLOBE], None, None),
        (2, [WEST, EAST], None, None),
        (3, [SHINE], None, 20),
        (0, [TOP, SIDE], 14, None),
        (4, [SIDE], 9, None),
        (5, [TOP], 9, None),
        (6, [GLINT], 2, 20),
    ]
    return styles, paths, shapes


# ---------------------------------------------------------------------------------------------------------------
# Encoder (FlatIconExporter.cpp, PathCommandQueue::Write)


def encode(styles, paths, shapes):
    out = bytearray(struct.pack("<I", 0x6669636E))  # FLAT_ICON_MAGIC 'ficn', little-endian: "ncif"
    out.append(len(styles))
    for style in styles:
        if style[0] == "solid":
            r, g, b, a = style[1]
            gray = r == g == b
            if gray:
                out += bytes((STYLE_GRAY_NO_ALPHA, r)) if a == 255 else bytes((STYLE_GRAY, r, a))
            else:
                out += bytes((STYLE_SOLID_NO_ALPHA, r, g, b)) if a == 255 else bytes((STYLE_SOLID, r, g, b, a))
            continue
        kind, matrix, stops = style
        alpha = any(c[3] < 255 for _, c in stops)
        gray = all(c[0] == c[1] == c[2] for _, c in stops)
        flags = GRADIENT_FLAG_TRANSFORM | (0 if alpha else GRADIENT_FLAG_NO_ALPHA) | (GRADIENT_FLAG_GRAYS if gray else 0)
        out += bytes((STYLE_GRADIENT, GRADIENT_LINEAR, flags, len(stops)))
        for v in matrix:
            out += float24(v)
        for offset, c in stops:
            out.append(offset)
            out += bytes(((c[0], c[3]) if alpha else (c[0],)) if gray else (c if alpha else c[:3]))

    out.append(len(paths))
    for nodes, closed in paths:
        assert 0 < len(nodes) < 256
        curves = any(not (p == pin == pout) for p, pin, pout in nodes)
        out += bytes(((PATH_FLAG_CLOSED if closed else 0) | (PATH_FLAG_USES_COMMANDS if curves else PATH_FLAG_NO_CURVES),
                      len(nodes)))
        if not curves:
            for p, _, _ in nodes:
                write_coord(out, p[0])
                write_coord(out, p[1])
            continue
        commands, points, last = [], bytearray(), (0.0, 0.0)  # PathCommandQueue starts from B_ORIGIN
        for p, pin, pout in nodes:
            if p == pin == pout:
                if p[0] == last[0]:
                    commands.append(CMD_VLINE)
                    write_coord(points, p[1])
                elif p[1] == last[1]:
                    commands.append(CMD_HLINE)
                    write_coord(points, p[0])
                else:
                    commands.append(CMD_LINE)
                    write_coord(points, p[0])
                    write_coord(points, p[1])
            else:
                commands.append(CMD_CURVE)
                for c in (p, pin, pout):
                    write_coord(points, c[0])
                    write_coord(points, c[1])
            last = p
        for i in range(0, len(commands), 4):
            out.append(sum(c << (2 * j) for j, c in enumerate(commands[i:i + 4])))
        out += points

    out.append(len(shapes))
    for style, path_indices, stroke, lod in shapes:
        out += bytes((SHAPE_PATH_SOURCE, style, len(path_indices))) + bytes(path_indices)
        flags = (SHAPE_FLAG_LOD_SCALE if lod is not None else 0) | (SHAPE_FLAG_HAS_TRANSFORMERS if stroke else 0)
        out.append(flags)
        if lod is not None:
            out += bytes((lod, 255))  # min, max visibility scale * 63.75; 255 is 4.0, "no maximum"
        if stroke:
            out += bytes((1, TRANSFORMER_STROKE, stroke + 128, ROUND_JOIN | (ROUND_CAP << 4), 4))
    return bytes(out)


# ---------------------------------------------------------------------------------------------------------------
# Strict decoder (FlatIconImporter.cpp, PathCommandQueue::Read). Fails on anything this icon does not use, on a
# reference to a missing style or path, and on trailing bytes.


class Reader:
    def __init__(self, data):
        self.data, self.pos = data, 0

    def u8(self):
        if self.pos >= len(self.data):
            raise ValueError("truncated HVIF at byte %d" % self.pos)
        self.pos += 1
        return self.data[self.pos - 1]

    def take(self, n):
        return bytes(self.u8() for _ in range(n))

    def coord(self):
        v = self.u8()
        if v & 128:
            return ((v & 127) << 8 | self.u8()) / 102.0 - 128.0
        return float(v) - 32.0

    def point(self):
        x = self.coord()
        return (x, self.coord())


def decode(data):
    r = Reader(data)
    if struct.unpack("<I", r.take(4))[0] != 0x6669636E:
        raise ValueError("bad magic")
    styles = []
    for _ in range(r.u8()):
        t = r.u8()
        if t == STYLE_SOLID:
            styles.append(("solid", tuple(r.take(4))))
        elif t == STYLE_SOLID_NO_ALPHA:
            styles.append(("solid", tuple(r.take(3)) + (255,)))
        elif t == STYLE_GRAY:
            g, a = r.take(2)
            styles.append(("solid", (g, g, g, a)))
        elif t == STYLE_GRAY_NO_ALPHA:
            g = r.u8()
            styles.append(("solid", (g, g, g, 255)))
        elif t == STYLE_GRADIENT:
            kind, flags, count = r.take(3)
            if kind != GRADIENT_LINEAR:
                raise ValueError("unexpected gradient type %d" % kind)
            matrix = tuple(read_float24(r.take(3)) for _ in range(6)) if flags & GRADIENT_FLAG_TRANSFORM else (
                1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
            alpha, gray = not flags & GRADIENT_FLAG_NO_ALPHA, bool(flags & GRADIENT_FLAG_GRAYS)
            stops = []
            for _ in range(count):
                offset = r.u8()
                if gray:
                    g = r.u8()
                    c = (g, g, g, r.u8() if alpha else 255)
                else:
                    c = tuple(r.take(4)) if alpha else tuple(r.take(3)) + (255,)
                stops.append((offset, c))
            styles.append(("linear", matrix, stops))
        else:
            raise ValueError("unexpected style type %d" % t)

    paths = []
    for _ in range(r.u8()):
        flags, count = r.take(2)
        nodes = []
        if flags & PATH_FLAG_NO_CURVES:
            for _ in range(count):
                p = r.point()
                nodes.append((p, p, p))
        elif flags & PATH_FLAG_USES_COMMANDS:
            command_bytes = r.take((count + 3) // 4)
            last = (0.0, 0.0)
            for i in range(count):
                cmd = (command_bytes[i // 4] >> (2 * (i % 4))) & 3
                if cmd == CMD_HLINE:
                    p = (r.coord(), last[1])
                    nodes.append((p, p, p))
                elif cmd == CMD_VLINE:
                    p = (last[0], r.coord())
                    nodes.append((p, p, p))
                elif cmd == CMD_LINE:
                    p = r.point()
                    nodes.append((p, p, p))
                else:
                    nodes.append((r.point(), r.point(), r.point()))
                last = nodes[-1][0]
        else:
            for _ in range(count):
                nodes.append((r.point(), r.point(), r.point()))
        paths.append((nodes, bool(flags & PATH_FLAG_CLOSED)))

    shapes = []
    for _ in range(r.u8()):
        if r.u8() != SHAPE_PATH_SOURCE:
            raise ValueError("unexpected shape type")
        style, count = r.take(2)
        indices = list(r.take(count))
        if style >= len(styles) or any(i >= len(paths) for i in indices):
            raise ValueError("shape refers to a missing style or path")
        flags = r.u8()
        if flags & ~(SHAPE_FLAG_LOD_SCALE | SHAPE_FLAG_HAS_TRANSFORMERS):
            raise ValueError("unexpected shape flags %#x" % flags)
        lod = None
        if flags & SHAPE_FLAG_LOD_SCALE:
            lod, top = r.take(2)
            if top != 255:
                raise ValueError("unexpected maximum LOD")
        stroke = None
        if flags & SHAPE_FLAG_HAS_TRANSFORMERS:
            if r.u8() != 1 or r.u8() != TRANSFORMER_STROKE:
                raise ValueError("expected one stroke transformer")
            width, options, miter = r.take(3)
            if options != ROUND_JOIN | (ROUND_CAP << 4) or miter != 4:
                raise ValueError("unexpected stroke options")
            stroke = width - 128
        shapes.append((style, indices, stroke, lod))
    if r.pos != len(data):
        raise ValueError("%d trailing bytes" % (len(data) - r.pos))
    return styles, paths, shapes


def check_round_trip(expected, data):
    """@brief Asserts that @p data decodes to @p expected exactly (coordinates and matrices already quantized)."""
    got = decode(data)
    for name, a, b in zip(("styles", "paths", "shapes"), expected, got):
        assert len(a) == len(b), "%s: %d encoded, %d decoded" % (name, len(a), len(b))
        for i, (x, y) in enumerate(zip(a, b)):
            assert x == y, "%s[%d] differs:\n  %r\n  %r" % (name, i, x, y)
    assert 300 <= len(data) <= 4096, "HVIF size %d is not sane for a small icon" % len(data)
    return got


# ---------------------------------------------------------------------------------------------------------------
# SVG, from the decoded model.


def path_d(nodes, closed):
    def f(p):
        return "%g,%g" % (round(p[0], 3), round(p[1], 3))

    d = ["M" + f(nodes[0][0])]
    pairs = list(zip(nodes, nodes[1:] + (nodes[:1] if closed else [])))
    for (p0, _, out0), (p1, in1, _) in pairs:
        d.append(("L" + f(p1)) if (out0 == p0 and in1 == p1) else ("C" + f(out0) + " " + f(in1) + " " + f(p1)))
    return " ".join(d) + (" Z" if closed else "")


def svg_color(c):
    return "#%02x%02x%02x" % c[:3], "%g" % round(c[3] / 255.0, 3)


def to_svg(styles, paths, shapes):
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64" viewBox="0 0 64 64">',
             "<!-- Generated by guest/icon/make_icon.py from the decoded HVIF; do not edit. -->", "<defs>"]
    for i, s in enumerate(styles):
        if s[0] == "solid":
            continue
        _, m, stops = s
        transform = 'gradientTransform="matrix(%s)"' % " ".join("%g" % round(v, 6) for v in m)
        lines.append('<linearGradient id="s%d" gradientUnits="userSpaceOnUse" x1="-64" y1="0" x2="64" y2="0" %s>'
                     % (i, transform))
        for offset, c in stops:
            color, opacity = svg_color(c)
            lines.append('<stop offset="%g" stop-color="%s" stop-opacity="%s"/>' % (round(offset / 255.0, 4), color,
                                                                                   opacity))
        lines.append("</linearGradient>")
    lines.append("</defs>")
    for style, indices, stroke, lod in shapes:
        s = styles[style]
        if s[0] == "solid":
            color, opacity = svg_color(s[1])
            paint = '%s" %s-opacity="%s' % (color, "stroke" if stroke else "fill", opacity)
        else:
            paint = "url(#s%d)" % style
        d = " ".join(path_d(*paths[i]) for i in indices)
        attrs = ('fill="none" stroke="%s" stroke-width="%d" stroke-linejoin="round" stroke-linecap="round"'
                 % (paint, stroke)) if stroke else 'fill="%s"' % paint
        comment = "" if lod is None else "<!-- only drawn from %d px up -->" % math.ceil(64 * lod / 63.75)
        lines.append('%s<path %s d="%s"/>' % (comment, attrs, d))
    lines.append("</svg>")
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------------------------------------------
# rdef
# ---------------------------------------------------------------------------------------------------------------
# Preview: a small rasterizer of the decoded model (non-zero fill, round-joined strokes, linear gradients
# clamped at the ends as agg's span_gradient does), 4x4 supersampling.

SS = 4


def flatten(nodes, closed, scale):
    pts = [(nodes[0][0][0] * scale, nodes[0][0][1] * scale)]
    pairs = list(zip(nodes, nodes[1:] + (nodes[:1] if closed else [])))
    for (p0, _, c0), (p1, c1, _) in pairs:
        steps = 1 if (c0 == p0 and c1 == p1) else 16
        for i in range(1, steps + 1):
            t = i / steps
            mt = 1 - t
            x = mt ** 3 * p0[0] + 3 * mt * mt * t * c0[0] + 3 * mt * t * t * c1[0] + t ** 3 * p1[0]
            y = mt ** 3 * p0[1] + 3 * mt * mt * t * c0[1] + 3 * mt * t * t * c1[1] + t ** 3 * p1[1]
            pts.append((x * scale, y * scale))
    return pts


def fill_mask(polys, n):
    mask = bytearray(n * n)
    edges = []
    for pts in polys:
        for (x0, y0), (x1, y1) in zip(pts, pts[1:] + pts[:1]):
            if y0 != y1:
                edges.append((x0, y0, x1, y1, 1 if y1 > y0 else -1))
    for row in range(n):
        y = row + 0.5
        xs = sorted((x0 + (y - y0) * (x1 - x0) / (y1 - y0), w) for x0, y0, x1, y1, w in edges
                    if min(y0, y1) <= y < max(y0, y1))
        winding = 0
        for (xa, w), (xb, _) in zip(xs, xs[1:]):
            winding += w
            if winding:
                for col in range(max(0, math.ceil(xa - 0.5)), min(n, math.ceil(xb - 0.5))):
                    mask[row * n + col] = 1
    return mask


def stroke_mask(polys, closed, width, n):
    mask, r = bytearray(n * n), width / 2.0
    for pts in polys:
        segs = list(zip(pts, pts[1:] + (pts[:1] if closed else [])))
        for (x0, y0), (x1, y1) in segs:
            dx, dy = x1 - x0, y1 - y0
            ll = dx * dx + dy * dy or 1e-12
            for row in range(max(0, int(min(y0, y1) - r)), min(n, int(max(y0, y1) + r) + 2)):
                py = row + 0.5
                for col in range(max(0, int(min(x0, x1) - r)), min(n, int(max(x0, x1) + r) + 2)):
                    px = col + 0.5
                    t = max(0.0, min(1.0, ((px - x0) * dx + (py - y0) * dy) / ll))
                    if (px - x0 - t * dx) ** 2 + (py - y0 - t * dy) ** 2 <= r * r:
                        mask[row * n + col] = 1
    return mask


def color_at(style, x, y):
    if style[0] == "solid":
        return style[1]
    _, (a, b, c, d, tx, ty), stops = style
    det = a * d - b * c
    gx, gy = (d * (x - tx) - c * (y - ty)) / det, (-b * (x - tx) + a * (y - ty)) / det
    t = (gx + 64) / 128
    t = max(0.0, min(1.0, t)) * 255
    if t <= stops[0][0]:
        return stops[0][1]
    for (o0, c0), (o1, c1) in zip(stops, stops[1:]):
        if t <= o1:
            f = (t - o0) / ((o1 - o0) or 1)
            return tuple(c0[i] + (c1[i] - c0[i]) * f for i in range(4))
    return stops[-1][1]


def render(styles, paths, shapes, size):
    """@brief Returns size*size premultiplied-free RGBA floats (0..1), transparent background."""
    n, scale = size * SS, size * SS / 64.0
    img = [[0.0, 0.0, 0.0, 0.0] for _ in range(size * size)]
    for style, indices, stroke, lod in shapes:
        if lod is not None and size / 64.0 < lod / 63.75:
            continue
        polys = [flatten(*paths[i], scale) for i in indices]
        mask = stroke_mask(polys, paths[indices[0]][1], stroke * scale, n) if stroke else fill_mask(polys, n)
        for py in range(size):
            for px in range(size):
                cover = sum(mask[(py * SS + j) * n + px * SS + i] for j in range(SS) for i in range(SS))
                if not cover:
                    continue
                c = color_at(styles[style], (px + 0.5) * 64 / size, (py + 0.5) * 64 / size)
                a = c[3] / 255.0 * cover / (SS * SS)
                dst = img[py * size + px]
                out_a = a + dst[3] * (1 - a)
                if out_a <= 0:
                    continue
                for k in range(3):
                    dst[k] = (c[k] / 255.0 * a + dst[k] * dst[3] * (1 - a)) / out_a
                dst[3] = out_a
    return img


def write_png(path, width, height, rows):
    raw = b"".join(b"\0" + bytes(row) for row in rows)

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def preview(decoded, path):
    """@brief One PNG: per background (Deskbar grey, white), each size at 1x and then enlarged to 128 px."""
    sizes = (16, 32, 64)
    renders = {s: render(*decoded, s) for s in sizes}
    pad, big = 8, 128
    width = pad + sum(s + pad for s in sizes) + len(sizes) * (big + pad)
    height = 2 * (big + pad) + pad
    canvas = [[160, 160, 160] * width for _ in range(height)]
    for band, bg in enumerate(((216, 216, 216), (255, 255, 255))):
        y0 = pad + band * (big + pad)
        for y in range(y0 - pad // 2, y0 + big + pad // 2):
            canvas[y] = canvas[y][:0] + list(bg) * width
        x = pad
        for s in sizes:
            for zoom in (1, big // s):
                for yy in range(s * zoom):
                    for xx in range(s * zoom):
                        p = renders[s][(yy // zoom) * s + xx // zoom]
                        row = canvas[y0 + yy]
                        for k in range(3):
                            row[3 * (x + xx) + k] = round(p[k] * 255 * p[3] + bg[k] * (1 - p[3]))
                x += s * zoom + pad
    write_png(path, width, height, canvas)


def splice_rdef(data):
    """@brief Replace the vector_icon block of NetNegative.rdef with @p data, leaving every other resource alone."""
    hexed = data.hex().upper()
    body = "\n".join('\t$"%s"' % hexed[i:i + 64] for i in range(0, len(hexed), 64))
    with open(RDEF_PATH) as f:
        text = f.read()
    text, n = re.subn(r"resource vector_icon \{\n.*?\n\};", lambda _: "resource vector_icon {\n%s\n};" % body, text,
                      count=1, flags=re.S)
    if n != 1:
        sys.exit("no `resource vector_icon { ... };` block in %s" % RDEF_PATH)
    with open(RDEF_PATH, "w") as f:
        f.write(text)


def main(argv):
    styles, paths, shapes = model()
    data = encode(styles, paths, shapes)
    decoded = check_round_trip((styles, paths, shapes), data)
    with open(SVG_PATH, "w") as f:
        f.write(to_svg(*decoded))
    splice_rdef(data)
    print("HVIF %d bytes: %d styles, %d paths (%d points), %d shapes; round trip OK"
          % (len(data), len(decoded[0]), len(decoded[1]), sum(len(p[0]) for p in decoded[1]), len(decoded[2])))
    if len(argv) == 3 and argv[1] == "--preview":
        preview(decoded, argv[2])
        print("wrote %s" % argv[2])
    elif len(argv) != 1:
        sys.exit("usage: make_icon.py [--preview out.png]")


if __name__ == "__main__":
    main(sys.argv)
