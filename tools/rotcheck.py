#!/usr/bin/env python3
"""Fixture generator and pixel oracle for CSS transform permutations.

A quarter turn and a mirror are rearrangements of the raster, so they can be
checked exactly: the fixture is a grid of absolutely positioned blocks at known
pixel coordinates, painted in flat colours, and every case says which colour
must end up at which point. No font metrics, no reflow, nothing to eyeball.

    python tools/rotcheck.py emit            # writes tests/rot.html
    python tools/rotcheck.py check shot.png  # asserts the render
    python tools/rotcheck.py check shot.png rounded   # ... incl. the
                                             # border-radius cases, which
                                             # need a build with
                                             # NSK_ROUND_BACKGROUNDS 1

`emit` and `check` share one CASES table, so the fixture and its expectations
cannot drift apart.
"""

import json
import os
import sys

# --- geometry -------------------------------------------------------------

COLS = 4
PITCH_X = 170
PITCH_Y = 170
ORIGIN_X = 20
ORIGIN_Y = 20
# Slack around each block, so a quarter turn of a non-square one has somewhere
# to go and the caption above it is never sampled.
INSET = 45

COLOURS = {
    "R": (0xFF, 0x00, 0x00),
    "G": (0x00, 0xC0, 0x00),
    "B": (0x00, 0x00, 0xFF),
    "Y": (0xFF, 0xFF, 0x00),
    "W": (0xFF, 0xFF, 0xFF),
    "K": (0x00, 0x00, 0x00),
    "C": (0x00, 0xC0, 0xC0),
    "M": (0xC0, 0x00, 0xC0),
}


def quad(w, h, turns=0, mx=False, my=False):
    """Where the four quadrants of a w x h block land after a permutation.

    Clockwise, in the y-down coordinates everything here uses; the rotation is
    applied first and the mirrors after it, which is the order the painter
    composes them in.
    """
    src = [(0.25, 0.25, "R"), (0.75, 0.25, "G"),
           (0.25, 0.75, "B"), (0.75, 0.75, "Y")]
    cx, cy = w / 2.0, h / 2.0
    out = []

    for fx, fy, col in src:
        dx, dy = fx * w - cx, fy * h - cy

        for _ in range(turns % 4):
            dx, dy = -dy, dx
        if mx:
            dx = -dx
        if my:
            dy = -dy

        out.append((int(round(cx + dx)), int(round(cy + dy)), col))

    return out


QUAD_HTML = ('<div style="{pos}width:{w}px;height:{h}px;font-size:0;'
             'line-height:0;{tf}">'
             '<i style="width:{hw}px;height:{hh}px;background:#f00"></i>'
             '<i style="width:{hw}px;height:{hh}px;background:#00c000"></i>'
             '<i style="width:{hw}px;height:{hh}px;background:#00f"></i>'
             '<i style="width:{hw}px;height:{hh}px;background:#ff0"></i>'
             '</div>')


def quad_case(name, tf, turns=0, mx=False, my=False, w=80, h=80, note=None):
    return {
        "name": name,
        "note": note,
        "html": QUAD_HTML,
        "vars": {"w": w, "h": h, "hw": w // 2, "hh": h // 2},
        "tf": tf,
        "samples": quad(w, h, turns, mx, my),
    }


# --- the cases ------------------------------------------------------------
#
# Every "quad" case paints the same four-colour block and differs only in the
# transform, so the expectation is the permutation and nothing else. The rest
# carry their own sample list.

CASES = [
    # ---- the layer path: a box with children -----------------------------
    quad_case("control", "", note="no transform at all"),
    quad_case("rotate-90", "transform:rotate(90deg);", turns=1),
    quad_case("rotate-180", "transform:rotate(180deg);", turns=2),
    quad_case("rotate-270", "transform:rotate(270deg);", turns=3),
    quad_case("rotate--90", "transform:rotate(-90deg);", turns=3),
    quad_case("rotate-half-turn", "transform:rotate(.5turn);", turns=2),
    quad_case("rotate-200grad", "transform:rotate(200grad);", turns=2),

    # ---- item 1: the spellings that did not even parse -------------------
    quad_case("rotateZ-180", "transform:rotateZ(180deg);", turns=2),
    quad_case("rotateX-180", "transform:rotateX(180deg);", my=True,
              note="a half turn about the horizontal axis is a mirror"),
    quad_case("rotateY-180", "transform:rotateY(180deg);", mx=True),
    quad_case("rotate3d-z", "transform:rotate3d(0,0,1,90deg);", turns=1),
    quad_case("rotate3d-negz", "transform:rotate3d(0,0,-1,90deg);", turns=3),
    quad_case("rotate3d-x", "transform:rotate3d(1,0,0,180deg);", my=True),

    # ---- item 2: matrix() ------------------------------------------------
    quad_case("matrix-half-turn", "transform:matrix(-1,0,0,-1,0,0);",
              mx=True, my=True,
              note="what every JS animation library writes for rotate(180deg)"),
    quad_case("matrix-quarter", "transform:matrix(0,1,-1,0,0,0);", turns=1),
    quad_case("matrix-mirror-x", "transform:matrix(-1,0,0,1,0,0);", mx=True),
    quad_case("matrix3d-flat", "transform:matrix3d(-1,0,0,0, 0,-1,0,0, "
                               "0,0,1,0, 0,0,0,1);", mx=True, my=True),

    # ---- permutations compose --------------------------------------------
    quad_case("rotate180-scaleX-1", "transform:rotate(180deg) scaleX(-1);",
              my=True, note="two mirrors that cancel on one axis"),
    quad_case("scaleX-1", "transform:scaleX(-1);", mx=True),
    quad_case("scaleY-1", "transform:scaleY(-1);", my=True),

    # ---- nothing to do ----------------------------------------------------
    quad_case("rotate-37", "transform:rotate(37deg);",
              note="an angle we do not paint: left alone, not approximated"),
    quad_case("rotate-360", "transform:rotate(360deg);"),
    quad_case("none", "transform:none;"),

    # ---- a non-square block, quarter turned ------------------------------
    quad_case("rotate-90-wide", "transform:rotate(90deg);", turns=1,
              w=80, h=40,
              note="the layer is the square that holds it either way round"),
]

# ---- item 3: the icon is a background-image, not an <img> -----------------
CASES.append({
    "name": "bg-image-180",
    "note": "background-image goes through the same composite an <img> does",
    "html": '<div style="{pos}width:80px;height:80px;'
            'background:url(rotquad.svg) no-repeat 0 0/80px 80px;{tf}"></div>',
    "vars": {},
    "tf": "transform:rotate(180deg);",
    "samples": quad(80, 80, mx=True, my=True),
})

# ---- the inner path: a replaced object ------------------------------------
CASES.append({
    "name": "img-180",
    "note": "an <img> was already turned; it must still be",
    "html": '<img src="rotquad.svg" width="80" height="80" '
            'style="{pos}{tf}">',
    "vars": {},
    "tf": "transform:rotate(180deg);",
    "samples": quad(80, 80, mx=True, my=True),
})
CASES.append({
    "name": "img-90",
    "html": '<img src="rotquad.svg" width="80" height="80" '
            'style="{pos}{tf}">',
    "vars": {},
    "tf": "transform:rotate(90deg);",
    "samples": quad(80, 80, turns=1),
})

# ---- item 5: a bare box, mirrored by exchanging its own edges -------------
CASES.append({
    "name": "triangle-180",
    "note": "a CSS triangle: borders on a zero-sized box, turned to point down",
    "html": '<div style="{pos}width:0;height:0;'
            'border-left:40px solid transparent;'
            'border-right:40px solid transparent;'
            'border-bottom:60px solid #f00;{tf}"></div>',
    "vars": {},
    "tf": "transform:rotate(180deg);",
    # Border box is 80 wide, 60 tall. Pointing up the base is at the bottom,
    # pointing down it is at the top -- sampled off the centre line, which is
    # inside the triangle whichever way it points.
    "samples": [(10, 6, "R"), (70, 6, "R"),
                (10, 54, "W"), (70, 54, "W"), (40, 30, "R")],
})
CASES.append({
    "name": "triangle-control",
    "html": '<div style="{pos}width:0;height:0;'
            'border-left:40px solid transparent;'
            'border-right:40px solid transparent;'
            'border-bottom:60px solid #f00;{tf}"></div>',
    "vars": {},
    "tf": "",
    "samples": [(10, 54, "R"), (70, 54, "R"),
                (10, 6, "W"), (70, 6, "W"), (40, 30, "R")],
})
# The same again on the other axis, and with the mirror asked for as a
# negative scale rather than a half turn.
TRI_X = ('<div style="{pos}width:0;height:0;'
         'border-top:30px solid transparent;'
         'border-bottom:30px solid transparent;'
         'border-left:60px solid #00f;{tf}"></div>')
CASES.append({
    "name": "triangle-x-control",
    "html": TRI_X,
    "vars": {},
    "tf": "",
    "samples": [(6, 10, "B"), (6, 50, "B"), (54, 10, "W"), (54, 50, "W")],
})
CASES.append({
    "name": "triangle-x-mirror",
    "note": "unequal edges on the horizontal axis, exchanged",
    "html": TRI_X,
    "vars": {},
    "tf": "transform:scaleX(-1);",
    "samples": [(54, 10, "B"), (54, 50, "B"), (6, 10, "W"), (6, 50, "W")],
})
CASES.append({
    "name": "borders-180",
    "note": "four differently coloured edges, exchanged in pairs",
    "html": '<div style="{pos}width:40px;height:40px;background:#fff;'
            'border-top:10px solid #f00;border-bottom:10px solid #00f;'
            'border-left:10px solid #00c000;border-right:10px solid #ff0;'
            '{tf}"></div>',
    "vars": {},
    "tf": "transform:rotate(180deg);",
    # Border box is 60x60. Top edge must now be blue, bottom red, left
    # yellow, right green.
    "samples": [(30, 5, "B"), (30, 55, "R"), (5, 30, "Y"), (55, 30, "G"),
                (30, 30, "W")],
})
CASES.append({
    "name": "borders-control",
    "html": '<div style="{pos}width:40px;height:40px;background:#fff;'
            'border-top:10px solid #f00;border-bottom:10px solid #00f;'
            'border-left:10px solid #00c000;border-right:10px solid #ff0;'
            '{tf}"></div>',
    "vars": {},
    "tf": "",
    "samples": [(30, 5, "R"), (30, 55, "B"), (5, 30, "G"), (55, 30, "Y")],
})
CASES.append({
    "name": "borders-mirror-x",
    "html": '<div style="{pos}width:40px;height:40px;background:#fff;'
            'border-top:10px solid #f00;border-bottom:10px solid #00f;'
            'border-left:10px solid #00c000;border-right:10px solid #ff0;'
            '{tf}"></div>',
    "vars": {},
    "tf": "transform:scaleX(-1);",
    "samples": [(30, 5, "R"), (30, 55, "B"), (5, 30, "Y"), (55, 30, "G")],
})
CASES.append({
    "name": "radius-180",
    "note": "one rounded corner, which must move to the opposite one",
    "html": '<div style="{pos}width:60px;height:60px;background:#f00;'
            'border-radius:30px 0 0 0;{tf}"></div>',
    "vars": {},
    "needs": "rounded",
    "tf": "transform:rotate(180deg);",
    "samples": [(4, 4, "R"), (56, 56, "W"), (56, 4, "R"), (4, 56, "R")],
})
CASES.append({
    "name": "radius-control",
    "html": '<div style="{pos}width:60px;height:60px;background:#f00;'
            'border-radius:30px 0 0 0;{tf}"></div>',
    "vars": {},
    "needs": "rounded",
    "tf": "",
    "samples": [(4, 4, "W"), (56, 56, "R"), (56, 4, "R"), (4, 56, "R")],
})

# ---- item 1 again: the whole declaration used to die with the unknown -----
CASES.append({
    "name": "translate-plus-rotateZ",
    "note": "the translate must survive the rotateZ beside it",
    "html": '<div style="{pos}width:40px;height:40px;background:#f00;'
            '{tf}"></div>',
    "vars": {},
    "tf": "transform:translateX(40px) rotateZ(180deg);",
    "samples": [(60, 20, "R"), (20, 20, "W")],
})
CASES.append({
    "name": "oblique-rotate3d-keeps-translate",
    "note": "an axis we cannot name drops the ITEM, never the declaration",
    "html": '<div style="{pos}width:40px;height:40px;background:#00f;'
            '{tf}"></div>',
    "vars": {},
    "tf": "transform:perspective(800px) rotate3d(1,1,0,20deg) "
          "translateY(40px);",
    "samples": [(20, 60, "B"), (20, 20, "W")],
})
CASES.append({
    "name": "matrix-translate-only",
    "note": "a sheared matrix keeps its translation and drops the shear",
    "html": '<div style="{pos}width:40px;height:40px;background:#00c0c0;'
            '{tf}"></div>',
    "vars": {},
    # Only the translation is asserted. A conforming browser SHEARS the box
    # over most of the cell, so there is no point on the page that says "the
    # shear was dropped" without also saying "this is not what a browser
    # does"; the divergence is deliberate and is documented, not tested.
    "tf": "transform:matrix(1,2,3,4,40,40);",
    "samples": [(60, 60, "C")],
})

# ---- text goes through the layer too --------------------------------------
CASES.append({
    "name": "text-180",
    "note": "ink in the top-left must end up in the bottom-right",
    "html": '<div style="{pos}width:80px;height:80px;background:#fff;'
            'overflow:hidden;font:bold 20px/22px sans-serif;color:#000;'
            '{tf}">Wg</div>',
    "vars": {},
    "tf": "transform:rotate(180deg);",
    "ink": [((44, 44, 80, 80), True), ((0, 0, 36, 36), False)],
    "samples": [],
})
CASES.append({
    "name": "text-control",
    "html": '<div style="{pos}width:80px;height:80px;background:#fff;'
            'overflow:hidden;font:bold 20px/22px sans-serif;color:#000;'
            '{tf}">Wg</div>',
    "vars": {},
    "tf": "",
    "ink": [((0, 0, 36, 36), True), ((44, 44, 80, 80), False)],
    "samples": [],
})

# ---- writing-mode: the inline axis stood up -------------------------------
#
# Asserted by the ORDER the two ends of one line appear in, not by exact
# pixels: the first character carries a red background, the last a blue one,
# and where those two land says which way the line runs. That is true of any
# engine, so these cases do not bake in this port's approximation -- laying
# the line out along the horizontal and turning the raster is right for Latin
# text (a real `text-orientation: mixed` turns the glyphs too) and wrong for a
# child with a physical width, which is why the fixture uses text.
WM_HTML = ('<div style="{pos}background:#fff;color:#000;'
           'font:bold 16px/20px sans-serif;{tf}">'
           '<b style="background:#f00;color:#f00">M</b>'
           'sPain'
           '<b style="background:#00f;color:#00f">t</b>'
           '</div>')

CASES.append({
    "name": "wm-horizontal-control",
    "note": "no writing-mode: the line runs across, left to right",
    "html": WM_HTML,
    "vars": {},
    "tf": "",
    "order": [("R", "B", "x")],
    "ink": [((34, 0, 110, 24), True)],
    "samples": [],
})
CASES.append({
    "name": "wm-vertical-rl",
    "note": "mspaintmeme.com's rail: the line stands up and reads downwards, "
            "in a column as narrow as it is tall",
    "html": WM_HTML,
    "vars": {},
    "tf": "writing-mode:vertical-rl;",
    "order": [("R", "B", "y")],
    "ink": [((34, 0, 110, 24), False)],
    "samples": [],
})
CASES.append({
    "name": "wm-vertical-lr",
    "note": "turns the same way; only the direction lines STACK differs",
    "html": WM_HTML,
    "vars": {},
    "tf": "writing-mode:vertical-lr;",
    "order": [("R", "B", "y")],
    "ink": [((34, 0, 110, 24), False)],
    "samples": [],
})
CASES.append({
    "name": "wm-rl-plus-180",
    "note": "the whole idiom: a turn plus a half turn reads bottom to top",
    "html": WM_HTML,
    "vars": {},
    "tf": "writing-mode:vertical-rl;transform:rotate(180deg);",
    "order": [("B", "R", "y")],
    "ink": [((34, 0, 110, 24), False)],
    "samples": [],
})
CASES.append({
    "name": "wm-rl-plus-90",
    "note": "and one more quarter turn lays it back across, reversed",
    "html": WM_HTML,
    "vars": {},
    "tf": "writing-mode:vertical-rl;transform:rotate(90deg);",
    "order": [("B", "R", "x")],
    "samples": [],
})

# ---- nested turns compose to nothing --------------------------------------
CASES.append({
    "name": "nested-180-180",
    "note": "a half turn inside a half turn is the identity",
    "html": '<div style="{pos}width:80px;height:80px;{tf}">'
            '<div style="width:80px;height:80px;font-size:0;line-height:0;'
            'transform:rotate(180deg)">'
            '<i style="width:40px;height:40px;background:#f00"></i>'
            '<i style="width:40px;height:40px;background:#00c000"></i>'
            '<i style="width:40px;height:40px;background:#00f"></i>'
            '<i style="width:40px;height:40px;background:#ff0"></i>'
            '</div></div>',
    "vars": {},
    "tf": "transform:rotate(180deg);",
    "samples": quad(80, 80),
})


# --- fixture --------------------------------------------------------------

HEAD = """<!DOCTYPE html>
<html><head><meta charset="utf-8">
<title>rot</title>
<style>
html,body{margin:0;padding:0;background:#fff;color:#000;
          font:11px/13px sans-serif}
i{display:inline-block;vertical-align:top}
.cap{position:absolute;width:%dpx;font:11px/13px sans-serif;color:#444}
</style></head><body>
<!-- Generated by tools/rotcheck.py -- do not edit by hand. -->
""" % (PITCH_X - 10)


def cell_origin(index):
    return (ORIGIN_X + (index % COLS) * PITCH_X,
            ORIGIN_Y + (index // COLS) * PITCH_Y)


def block_origin(index):
    cx, cy = cell_origin(index)
    return cx + INSET, cy + INSET


def emit(path):
    out = [HEAD]

    for i, case in enumerate(CASES):
        cx, cy = cell_origin(i)
        bx, by = block_origin(i)
        pos = "position:absolute;left:%dpx;top:%dpx;" % (bx, by)

        out.append('<div class="cap" style="left:%dpx;top:%dpx">%s</div>\n'
                   % (cx, cy, case["name"]))
        out.append(case["html"].format(pos=pos, tf=case["tf"],
                                       **case["vars"]))
        out.append("\n")

    rows = (len(CASES) + COLS - 1) // COLS
    out.append('<div style="position:absolute;left:0;top:%dpx;width:1px;'
               'height:1px"></div>\n' % (ORIGIN_Y + rows * PITCH_Y))
    out.append("</body></html>\n")

    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("".join(out))

    print("wrote %s (%d cases, %d rows)" % (path, len(CASES), rows))


SVG = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 80 80"
     width="80" height="80">
  <rect x="0"  y="0"  width="40" height="40" fill="#ff0000"/>
  <rect x="40" y="0"  width="40" height="40" fill="#00c000"/>
  <rect x="0"  y="40" width="40" height="40" fill="#0000ff"/>
  <rect x="40" y="40" width="40" height="40" fill="#ffff00"/>
</svg>
"""


# --- oracle ---------------------------------------------------------------

def near(pixel, want, tol=40):
    return all(abs(int(a) - int(b)) <= tol for a, b in zip(pixel[:3], want))


# Where an `order` check looks for its two marker colours, relative to the
# block's origin. Wide enough for a line turned any way up, and inside the
# cell either way.
SEARCH = (-40, -40, 130, 130)


def first_at(px, w, h, bx, by, want, axis):
    """Smallest x (or y) at which  want appears near the block."""
    x0, y0, x1, y1 = SEARCH
    best = None

    for y in range(max(by + y0, 0), min(by + y1, h)):
        for x in range(max(bx + x0, 0), min(bx + x1, w)):
            if not near(px[x, y], want):
                continue
            v = (x - bx) if axis == "x" else (y - by)
            if best is None or v < best:
                best = v

    return best


def check(path, have=()):
    """`have` names the optional features this build was made with, so a case
    that asserts one the port ships turned off (border-radius painting, see
    NSK_ROUND_BACKGROUNDS) is skipped rather than failed."""
    from PIL import Image

    img = Image.open(path).convert("RGB")
    px = img.load()
    w, h = img.size
    fails = []
    checked = 0

    for i, case in enumerate(CASES):
        bx, by = block_origin(i)
        bad = []

        if case.get("needs") and case["needs"] not in have:
            print("skip %-28s (needs %s)" % (case["name"], case["needs"]))
            continue

        for dx, dy, col in case["samples"]:
            x, y = bx + dx, by + dy
            checked += 1

            if x >= w or y >= h:
                bad.append("(%d,%d) off the page" % (dx, dy))
                continue

            if not near(px[x, y], COLOURS[col]):
                bad.append("(%d,%d) want %s%s got #%02x%02x%02x"
                           % (dx, dy, col, COLOURS[col], *px[x, y]))

        for a, b, axis in case.get("order", []):
            checked += 1
            pa = first_at(px, w, h, bx, by, COLOURS[a], axis)
            pb = first_at(px, w, h, bx, by, COLOURS[b], axis)

            if pa is None or pb is None:
                bad.append("%s/%s not both found (%s=%s, %s=%s)"
                           % (a, b, a, pa, b, pb))
            elif pa >= pb:
                bad.append("%s must come before %s along %s, but %s=%d %s=%d"
                           % (a, b, axis, a, pa, b, pb))

        for (x0, y0, x1, y1), want_ink in case.get("ink", []):
            found = False
            checked += 1

            for y in range(by + y0, min(by + y1, h)):
                for x in range(bx + x0, min(bx + x1, w)):
                    r, g, b = px[x, y]
                    if r + g + b < 300:
                        found = True
                        break
                if found:
                    break

            if found != want_ink:
                bad.append("ink in (%d,%d)-(%d,%d): want %s, got %s"
                           % (x0, y0, x1, y1, want_ink, found))

        status = "ok  " if not bad else "FAIL"
        print("%s %-28s %s" % (status, case["name"],
                               "" if not bad else "; ".join(bad)))
        if bad:
            fails.append(case["name"])

    print("\n%d checks over %d cases, %d case(s) failed"
          % (checked, len(CASES), len(fails)))
    return 1 if fails else 0


def main():
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

    if len(sys.argv) < 2:
        print(__doc__)
        return 2

    if sys.argv[1] == "emit":
        emit(os.path.join(here, "tests", "rot.html"))
        svg = os.path.join(here, "tests", "rotquad.svg")
        with open(svg, "w", encoding="utf-8", newline="\n") as f:
            f.write(SVG)
        print("wrote %s" % svg)
        return 0

    if sys.argv[1] == "check":
        return check(sys.argv[2], set(sys.argv[3:]))

    if sys.argv[1] == "dump":
        print(json.dumps([{"name": c["name"],
                           "origin": block_origin(i),
                           "samples": c["samples"]}
                          for i, c in enumerate(CASES)], indent=1))
        return 0

    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
