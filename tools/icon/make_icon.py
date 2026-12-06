#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Druware
"""
@file make_icon.py
@brief The Kite icon: a diamond kite in 3/4 view with a globe graticule printed on its sail, a coral tail of bows
and a navy string. Authored once as geometry.

Writes, next to this script, kite-hvif.svg (a preview generated from the decoded HVIF) and kite.svg (the
large-format marketing icon, same geometry with more detail), and replaces the `resource vector_icon { ... };` block
of ../../NetNegative.rdef in place.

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
SVG_PATH = os.path.join(HERE, "kite-hvif.svg")
MARKETING_PATH = os.path.join(HERE, "kite.svg")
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


def linear(p0, p1, stops):
    dx, dy = p1[0] - p0[0], p1[1] - p0[1]
    s = math.hypot(dx, dy) / 128.0
    a = math.atan2(dy, dx)
    m = (s * math.cos(a), s * math.sin(a), -s * math.sin(a), s * math.cos(a), (p0[0] + p1[0]) / 2, (p0[1] + p1[1]) / 2)
    return ("linear", tuple(q24(v) for v in m), stops)


def rgba(hexcode, alpha=255):
    return (int(hexcode[0:2], 16), int(hexcode[2:4], 16), int(hexcode[4:6], 16), alpha)


def snap(path):
    """@brief @p path with every coordinate rounded to a whole unit: one byte each in HVIF instead of two."""
    nodes, closed = path
    return [tuple((float(round(x)), float(round(y))) for x, y in node) for node in nodes], closed


def poly(points, closed=True):
    """@brief A straight-edged path through the canvas @p points."""
    return [(qp(p), qp(p), qp(p)) for p in points], closed


# Kite geometry, shared by the HVIF model and the marketing SVG. A diamond kite leans to the right and is turned
# well away from the viewer; it is drawn in its own flat "sail" space (x right, y down, origin at the spar
# crossing) and mapped to the canvas by one affine projection, so curves stay exact. The sail is a slab: its
# thickness shows as two dark side faces on the bottom-right edges. A coral tail of bows streams down to the
# right, the string runs to the lower left.

KITE_O = (31.0, 21.0)                        # canvas point of the spar crossing
KITE_EX, KITE_EY = (0.68, 0.34), (-0.36, 0.93)  # canvas images of the sail's x and y unit vectors (x foreshortened)
KITE_DEPTH = (2.6, 1.8)                      # the slab's thickness as a canvas offset, toward the bottom right
TOP, RIGHT, BOTTOM, LEFT, CROSS = (0, -18), (17, 0), (0, 28), (-17, 0), (0, 0)
GRID_R = 10.5                                # the globe printed round the crossing


def kite_pt(p, dx=0.0, dy=0.0):
    """@brief Canvas point of sail point @p p, shifted by (@p dx, @p dy)."""
    x, y = p
    return (KITE_O[0] + x * KITE_EX[0] + y * KITE_EY[0] + dx, KITE_O[1] + x * KITE_EX[1] + y * KITE_EY[1] + dy)


def on_sail(path, dx=0.0, dy=0.0):
    """@brief A sail-space path projected onto the canvas (an affine map, so curve handles map exactly)."""
    nodes, closed = path
    return [tuple(qp(kite_pt(c, dx, dy)) for c in node) for node in nodes], closed


def sail(dx=0.0, dy=0.0):
    return on_sail(poly([TOP, RIGHT, BOTTOM, LEFT]), dx, dy)


def sail_panel(a, b):
    return on_sail(poly([CROSS, a, b]))


def side(a, b):
    """@brief The slab's side face under sail edge @p a - @p b."""
    return poly([kite_pt(a), kite_pt(b), kite_pt(b, *KITE_DEPTH), kite_pt(a, *KITE_DEPTH)])


def slab():
    """@brief Outline of the whole slab (sail plus its sides), for the contour."""
    return poly([kite_pt(TOP), kite_pt(TOP, *KITE_DEPTH), kite_pt(RIGHT, *KITE_DEPTH), kite_pt(BOTTOM, *KITE_DEPTH),
                 kite_pt(BOTTOM), kite_pt(LEFT)])


def arc(p0, p1, bulge):
    """@brief A sail-space cubic from @p p0 to @p p1, bowed by @p bulge along y (a parallel of the globe)."""
    k = 0.55
    c0 = (p0[0] + (p1[0] - p0[0]) * (1 - k) / 2, p0[1] + bulge)
    c1 = (p1[0] - (p1[0] - p0[0]) * (1 - k) / 2, p1[1] + bulge)
    return p0, c0, c1, p1


def segment(p0, c0, c1, p1):
    """@brief A single-cubic open path."""
    return [(p0, p0, c0), (p1, c1, p1)], False


def graticule(meridians=(0.5,), parallels=(0.5,)):
    """@brief Sail-space globe lines cut at the spars into quarters, as (on a light panel, cubic) pairs. The spars
    split the sail into its four panels, so each quarter lies on exactly one panel: the cream ones are the
    top-left (x < 0, y < 0) and bottom-right. The cross spar doubles as the equator, the upright as the central
    meridian."""
    r, out = GRID_R, []
    for rx in [r] + [f * r for f in meridians]:
        nodes = ellipse(0, 0, rx, r)[0]  # top, right, bottom, left: one quarter per segment
        for (p0, _, c0), (p1, c1, _) in zip(nodes, nodes[1:] + nodes[:1]):
            mid = ((p0[0] + p1[0]) / 2, (p0[1] + p1[1]) / 2)
            out.append(((mid[0] < 0) == (mid[1] < 0), (p0, c0, c1, p1)))
    for f in parallels:
        half = r * math.sqrt(1 - f * f)
        for y in (-f * r, f * r):
            p0, c0, c1, p1 = arc((-half, y), (half, y), 1.8)
            # de Casteljau at t = 0.5: the arc is symmetric, so this cuts it at the upright spar
            q0, q1, q2 = [((a[0] + b[0]) / 2, (a[1] + b[1]) / 2) for a, b in ((p0, c0), (c0, c1), (c1, p1))]
            r0, r1 = ((q0[0] + q1[0]) / 2, (q0[1] + q1[1]) / 2), ((q1[0] + q2[0]) / 2, (q1[1] + q2[1]) / 2)
            m = ((r0[0] + r1[0]) / 2, (r0[1] + r1[1]) / 2)
            out += [(y < 0, (p0, q0, r0, m)), (y > 0, (m, r1, q2, p1))]
    return out


def tail_nodes():
    """@brief The tail as canvas nodes, from the bottom corner down and away to the right."""
    b = kite_pt(BOTTOM)
    return [(qp(b), qp(b), qp((b[0] + 1, b[1] + 6))),
            (qp((31, 55)), qp((26, 55)), qp((36, 55))),
            (qp((44, 52)), qp((39, 51)), qp((49, 53))),
            (qp((58, 58)), qp((54, 57)), qp((58, 58)))], False


def along(nodes, closed, fractions):
    """@brief (point, unit tangent) at each arc-length fraction of a path."""
    pts = flatten(nodes, closed, 1.0)
    lens = [0.0]
    for a, b in zip(pts, pts[1:]):
        lens.append(lens[-1] + math.hypot(b[0] - a[0], b[1] - a[1]))
    out = []
    for f in fractions:
        target = f * lens[-1]
        i = next(k for k in range(1, len(pts)) if lens[k] >= target)
        (x0, y0), (x1, y1) = pts[i - 1], pts[i]
        t = (target - lens[i - 1]) / ((lens[i] - lens[i - 1]) or 1)
        d = math.hypot(x1 - x0, y1 - y0) or 1
        out.append(((x0 + (x1 - x0) * t, y0 + (y1 - y0) * t), ((x1 - x0) / d, (y1 - y0) / d)))
    return out


BOWS = (0.3, 0.62, 0.94)                    # tail fractions; the last bow is LOD only in the HVIF


def bow(p, tangent, w=5.0, h=3.4):
    """@brief A bow-tie across the tail at @p p: two triangles meeting at the knot (non-zero fill keeps both)."""
    (x, y), (tx, ty) = p, tangent
    nx, ny = -ty, tx
    return [(x + w * nx + h * tx, y + w * ny + h * ty), (x + w * nx - h * tx, y + w * ny - h * ty),
            (x - w * nx + h * tx, y - w * ny + h * ty), (x - w * nx - h * tx, y - w * ny - h * ty)]


def string_nodes():
    """@brief The flying line, from the bridle just left of the crossing down to the lower left, sagging."""
    s = kite_pt((-3, 3))
    return [(qp(s), qp(s), qp((s[0] - 6, s[1] + 14))), (qp((3, 61)), qp((9, 52)), qp((3, 61)))], False


def model():
    """@brief Back to front: the string, the tail (contour, coral ribbon, bows), then the kite (contour round the
    whole slab, its two dark side faces, four gradient panels, the globe graticule in navy on the cream panels and
    cream on the blue ones, the spars, a glint on the lit edges). Light from the top left, one navy contour 2.5
    units outside the kite, as Haiku's own icons; the thin tail gets a lighter one so it stays coral at 16 px.
    The string, the graticule, the spars, the glint and the last bow are LOD shapes (from 21 px up); at 16 px the
    icon is a solid diamond kite with a coral tail and two bows.
    """
    def grad(p0, p1, stops, alpha=255):
        return linear(p0, p1, [(o, rgba(c, alpha)) for o, c in stops])

    k = kite_pt
    styles = [
        ("solid", rgba("102653")),                                                      # 0 contour, string
        grad(k(TOP), k(RIGHT, *KITE_DEPTH), [(0, "3A47B0"), (255, "232D7E")]),          # 1 upper side, Indigo
        grad(k(RIGHT), k(BOTTOM, *KITE_DEPTH), [(0, "232D7E"), (255, "141C55")]),       # 2 lower side, in shade
        grad(k((-10, -14)), k((-2, 0)), [(0, "FFFFFF"), (255, "F2DFB4")]),              # 3 top-left panel, Cream
        grad(k((3, -14)), k((12, 2)), [(0, "9CD0FB"), (255, "3D9CF2")]),                # 4 top-right, Web Blue
        grad(k((3, 0)), k((10, 24)), [(0, "F8EBC8"), (255, "CDB27C")]),                 # 5 bottom-right, shaded Cream
        grad(k((-12, 0)), k((-2, 24)), [(0, "6584E8"), (110, "303B9B"), (255, "1E2A72")]),  # 6 bottom-left, Indigo
        ("solid", rgba("102653", 170)),                                                 # 7 graticule on cream
        ("solid", rgba("FFF4D9", 210)),                                                 # 8 graticule on blue, spars
        ("solid", rgba("FF7A70")),                                                      # 9 tail, light Coral
        ("solid", rgba("FF6258")),                                                      # 10 bows, Coral
        ("solid", rgba("FFFFFF", 150)),                                                 # 11 glint
    ]

    paths, ix = [], {}

    def add(name, *ps):
        ix[name] = list(range(len(paths), len(paths) + len(ps)))
        paths.extend(snap(p) for p in ps)

    tail = tail_nodes()
    bows = [poly(bow(p, t)) for p, t in along(*tail, BOWS)]
    grid = graticule(meridians=(0.55,), parallels=(0.55,))
    add("string", string_nodes())
    add("tail", tail)
    add("bows", *bows[:2])
    add("bow3", bows[2])
    add("slab", slab())
    add("upper", side(TOP, RIGHT))
    add("lower", side(RIGHT, BOTTOM))
    add("tl", sail_panel(TOP, LEFT))
    add("tr", sail_panel(TOP, RIGHT))
    add("br", sail_panel(BOTTOM, RIGHT))
    add("bl", sail_panel(BOTTOM, LEFT))
    # The globe's outline (the first four quarters) is kept off the integer grid, where its snapped arcs kink;
    # the thin inner lines are snapped like everything else.
    for name, light in (("light", True), ("dark", False)):
        quarters = [(i < 4, c) for i, (lt, c) in enumerate(grid) if lt == light]
        ix["rim_" + name] = list(range(len(paths), len(paths) + sum(rim for rim, _ in quarters)))
        paths.extend(on_sail(segment(*c)) for rim, c in quarters if rim)
        add("grid_" + name, *(on_sail(segment(*c)) for rim, c in quarters if not rim))
    add("spars", on_sail(line(TOP, BOTTOM)), on_sail(line(LEFT, RIGHT)))
    add("glint", line(k((-14, -1.5)), k((-1.5, -15.5))))

    def at(*names):
        return [i for n in names for i in ix[n]]

    shapes = [  # (style, paths, stroke width, minimum LOD byte)
        (0, at("string"), 2, 20),
        (0, at("tail"), 6, None),   # one unit of navy each side of a four-unit coral ribbon
        (0, at("bows"), 3, None),
        (0, at("bow3"), 3, 20),
        (9, at("tail"), 4, None),
        (10, at("bows"), None, None),
        (10, at("bow3"), None, 20),
        (0, at("slab"), 5, None),
        (0, at("slab"), None, None),
        (1, at("upper"), None, None),
        (2, at("lower"), None, None),
        (3, at("tl"), None, None),
        (4, at("tr"), None, None),
        (5, at("br"), None, None),
        (6, at("bl"), None, None),
        (7, at("rim_light"), 2, 20),
        (8, at("rim_dark"), 2, 20),
        (7, at("grid_light"), 1, 20),
        (8, at("grid_dark"), 1, 20),
        (8, at("spars"), 1, 20),
        (11, at("glint"), 2, 20),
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


def marketing_svg():
    """@brief The large-format Kite icon: the HVIF's composition at full precision, with the detail the HVIF drops
    (fabric sheen, finer graticule lines, spar shading and tips, a lit slab edge, bow creases and knots, the knot
    tying the tail on). Plain gradients and shapes only, no filters or clip paths, so it renders the same
    everywhere.
    """
    k = kite_pt

    def d(path):
        return path_d(*path)

    def stops_xml(stops):
        return "".join('<stop offset="%g" stop-color="#%s"%s/>' % (o, c, "" if a == 1 else ' stop-opacity="%g"' % a)
                       for o, c, a in stops)

    def linear_def(name, p0, p1, stops):
        return ('<linearGradient id="%s" gradientUnits="userSpaceOnUse" x1="%g" y1="%g" x2="%g" y2="%g">%s'
                '</linearGradient>' % (name, p0[0], p0[1], p1[0], p1[1], stops_xml(stops)))

    def radial_def(name, c, rr, stops, f=None):
        f = f or c
        return ('<radialGradient id="%s" gradientUnits="userSpaceOnUse" cx="%g" cy="%g" r="%g" fx="%g" fy="%g">%s'
                '</radialGradient>' % (name, c[0], c[1], rr, f[0], f[1], stops_xml(stops)))

    navy = "102653"
    panels = {"tl": sail_panel(TOP, LEFT), "tr": sail_panel(TOP, RIGHT), "br": sail_panel(BOTTOM, RIGHT),
              "bl": sail_panel(BOTTOM, LEFT)}
    tail = tail_nodes()
    knots = along(*tail, BOWS)
    grid = graticule(meridians=(0.55,), parallels=(0.55,))
    fine = graticule(meridians=(0.25,), parallels=(0.85,))[4:]  # extra lines, without a second outline
    bottom = k(BOTTOM)

    defs = [
        linear_def("upper", k(TOP), k(RIGHT, *KITE_DEPTH), [(0, "4A57C4", 1), (1, "262F86", 1)]),
        linear_def("lower", k(RIGHT), k(BOTTOM, *KITE_DEPTH), [(0, "262F86", 1), (1, "10174A", 1)]),
        linear_def("tl", k((-10, -14)), k((0, 0)), [(0, "FFFFFF", 1), (.5, "FFF4D9", 1), (1, "EBD5A3", 1)]),
        linear_def("tr", k((3, -14)), k((13, 2)), [(0, "A6D5FB", 1), (.45, "3D9CF2", 1), (1, "2F7FD0", 1)]),
        linear_def("br", k((3, 0)), k((11, 24)), [(0, "FBF0D4", 1), (.55, "E6D1A2", 1), (1, "C4A672", 1)]),
        linear_def("bl", k((-13, 0)), k((-2, 24)), [(0, "6F8DEA", 1), (.4, "303B9B", 1), (1, "1A2466", 1)]),
        radial_def("sheen", k((-7, -9)), 24, [(0, "FFFFFF", .45), (.5, "FFFFFF", .08), (1, "FFFFFF", 0)]),
        linear_def("tail", bottom, (58, 58), [(0, "FF9A92", 1), (1, "FF6F65", 1)]),
        linear_def("bow", (20, 46), (60, 62), [(0, "FFA49B", 1), (.5, "FF6258", 1), (1, "E24A40", 1)]),
    ]

    def lines(quarters, light, colour, opacity, width):
        return ('<path d="%s" fill="none" stroke="#%s" stroke-opacity="%g" stroke-width="%g" '
                'stroke-linecap="round"/>' % (" ".join(d(on_sail(segment(*c))) for lt, c in quarters if lt == light),
                                              colour, opacity, width))

    body = [
        # string
        '<path d="%s" fill="none" stroke="#%s" stroke-width="1" stroke-linecap="round"/>' % (d(string_nodes()), navy),
        # tail: a coral ribbon with a thin contour, bows with a crease and a knot
        '<path d="%s" fill="none" stroke="#%s" stroke-width="5.2" stroke-linecap="round"/>' % (d(tail), navy),
        '<g stroke="#%s" stroke-width="2.6" stroke-linejoin="round">%s</g>' % (navy, "".join(
            '<path d="%s"/>' % d(poly(bow(p, t))) for p, t in knots)),
        '<path d="%s" fill="none" stroke="url(#tail)" stroke-width="3.4" stroke-linecap="round"/>' % d(tail),
        '<path d="%s" fill="none" stroke="#FFFFFF" stroke-opacity=".45" stroke-width=".8" stroke-linecap="round" '
        'transform="translate(-.5 -.7)"/>' % d(tail),
    ]
    for p, t in knots:
        a, b, c, e = bow(p, t)
        body += ['<path d="%s" fill="url(#bow)"/>' % d(poly([a, b, c, e])),
                 '<path d="%s" fill="#FFFFFF" fill-opacity=".3"/>' % d(poly([a, b, p])),
                 '<circle cx="%g" cy="%g" r="1.3" fill="#FF6258" stroke="#%s" stroke-width=".8"/>' % (p[0], p[1],
                                                                                                   navy)]
    body += [
        # kite: contour round the slab, its two side faces, the panels, a sheen
        '<path d="%s" fill="#%s" stroke="#%s" stroke-width="4" stroke-linejoin="round"/>' % (d(slab()), navy, navy),
        '<path d="%s" fill="url(#upper)"/>' % d(side(TOP, RIGHT)),
        '<path d="%s" fill="url(#lower)"/>' % d(side(RIGHT, BOTTOM)),
        '<path d="%s" fill="none" stroke="#8FA8F0" stroke-opacity=".7" stroke-width=".6" stroke-linecap="round"/>'
        % d(poly([k(TOP, *KITE_DEPTH), k(RIGHT, *KITE_DEPTH)], False)),
    ] + ['<path d="%s" fill="url(#%s)"/>' % (d(pp), n) for n, pp in panels.items()] + [
        '<path d="%s" fill="url(#sheen)"/>' % d(sail()),
        # the globe printed on the sail: navy on the cream panels, cream on the blue ones; outline heaviest
        lines(fine, True, navy, .35, .45), lines(fine, False, "FFF4D9", .5, .45),
        lines(grid[4:], True, navy, .8, .8), lines(grid[4:], False, "FFF4D9", .85, .8),
        lines(grid[:4], True, navy, .9, 1.3), lines(grid[:4], False, "FFF4D9", .95, 1.3),
        # spars: a shadow, the cream spar, tips and the crossing lashing
        '<path d="%s" fill="none" stroke="#%s" stroke-opacity=".35" stroke-width="1.3" stroke-linecap="round"/>' % (
            d(on_sail(line(TOP, BOTTOM), .5, .5)) + " " + d(on_sail(line(LEFT, RIGHT), .5, .5)), navy),
        '<path d="%s" fill="none" stroke="#FFF4D9" stroke-width="1.1" stroke-linecap="round"/>' % (
            d(on_sail(line(TOP, BOTTOM))) + " " + d(on_sail(line(LEFT, RIGHT)))),
        '<g fill="#%s">%s</g>' % (navy, "".join('<circle cx="%g" cy="%g" r=".9"/>' % k(c)
                                               for c in (TOP, RIGHT, LEFT, CROSS))),
        # glint along the lit edges
        '<path d="%s" fill="none" stroke="#FFFFFF" stroke-opacity=".85" stroke-width="1" stroke-linecap="round"/>'
        % d(poly([k((-14.5, -1.4)), k((-1.4, -16.0)), k((1.7, -15.2))], False)),
        # where the tail is tied on: a small coral knot at the bottom point
        '<circle cx="%g" cy="%g" r="1.8" fill="#FF6258" stroke="#%s" stroke-width="1"/>' % (bottom[0], bottom[1],
                                                                                          navy),
    ]
    return "\n".join(['<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 64 64">',
                      "<!-- Kite, large-format icon. Generated by tools/icon/make_icon.py; do not edit. -->",
                      "<defs>"] + defs + ["</defs>"] + body + ["</svg>"]) + "\n"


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
    with open(MARKETING_PATH, "w") as f:
        f.write(marketing_svg())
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
