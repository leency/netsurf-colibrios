#!/usr/bin/env python3
"""Merge the Font Awesome Free faces into the res/fonts/icons.ttf the port loads.

The port has no font-family matching -- fb_icon_glyph() in
frontends/kolibrios/font_freetype.c looks a Private Use Area codepoint up in one
face and draws whatever it finds -- so shipping the upstream files separately
buys nothing and costs a face, a file and a disk read each. Upstream splits them
because the web asks for them by name; we only ever ask by codepoint.

What the split is worth, measured on 6.7.2:

    Solid       1976 codepoints   the default any bare `fa fa-x` class resolves to
    Brands       599, 502 unique  logos, kept
    Regular      436,   0 unique  the outline cut of icons Solid already has
    v4compat      38,   0 unique  once Brands is in; FA4 codes reassigned in 5/6

So Regular and v4compat are dropped outright: every codepoint they carry is
covered, and for the reassigned v4 codes preferring today's meaning is what a
browser reading today's web wants. Brands is merged into Solid, which wins the
97 codepoints they share.

fontTools' own Merger was tried first and is far slower here (it merges layout
tables this bundle has already had stripped). This copies glyf and hmtx entries
across directly, pulling in composite components, and renames them out of the
way of Solid's own glyph names.

Like strip-fonts.py this verifies rather than asserts: every codepoint expected
in the result is traced and compared against the outline it had in the face it
came from, and nothing is installed if any of them moved.

    python tools/merge-icon-fonts.py <dir-with-the-upstream-ttfs> \\
                                     netsurf-all-3.11/netsurf/frontends/kolibrios/res/fonts/icons.ttf

The input directory is the webfonts/ directory of the fontawesome-free-<v>-web
release zip (the desktop zip ships OTFs, which are ~2.5x the size here).
"""

import os
import sys
import importlib.util

from fontTools.ttLib import TTFont

# strip-fonts.py is not importable by name (the hyphen), and its glyph_shapes()
# is exactly the outline trace this needs -- same tracer, so the two scripts
# agree on what "unchanged" means.
_spec = importlib.util.spec_from_file_location(
        "strip_fonts", os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                    "strip-fonts.py"))
_sf = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_sf)
glyph_shapes = _sf.glyph_shapes

BASE = "fa-solid-900.ttf"
# Donors, in the order they get to claim a codepoint the base does not have.
DONORS = [("br", "fa-brands-400.ttf")]


def merge_donor(base, donor, tag, want):
    """Copy every codepoint \\a donor has and \\a base does not into base."""
    base_cmap = dict(base.getBestCmap())
    donor_cmap = dict(donor.getBestCmap())
    donor_shapes = glyph_shapes(donor)

    new_cps = sorted(c for c in donor_cmap if c not in base_cmap)

    # A composite glyph is drawn from other glyphs by index, so the components
    # have to come across too even when nothing points a codepoint at them.
    need = set()
    queue = [donor_cmap[c] for c in new_cps]
    while queue:
        name = queue.pop()
        if name in need:
            continue
        need.add(name)
        if donor["glyf"][name].isComposite():
            queue += [comp.glyphName
                      for comp in donor["glyf"][name].components]

    rename = {name: "%s.%s" % (tag, name) for name in need}

    # Read the order before the inserts below: assigning into glyf appends the
    # name to it, so building the new order afterwards lists each donor glyph
    # twice -- which costs a duplicate outline apiece and still verifies clean,
    # since both copies draw the same thing.
    order = base.getGlyphOrder() + [rename[n] for n in sorted(need)]

    for name in sorted(need):
        glyph = donor["glyf"][name]
        if glyph.isComposite():
            for comp in glyph.components:
                comp.glyphName = rename[comp.glyphName]
        base["glyf"][rename[name]] = glyph
        base["hmtx"][rename[name]] = donor["hmtx"][name]

    base.setGlyphOrder(order)
    base["maxp"].numGlyphs = len(order)

    for cp in new_cps:
        for sub in base["cmap"].tables:
            if sub.isUnicode():
                sub.cmap[cp] = rename[donor_cmap[cp]]
        want[cp] = donor_shapes[donor_cmap[cp]]

    return len(new_cps), len(need)


def main(argv):
    if len(argv) != 3:
        sys.stderr.write("usage: merge-icon-fonts.py <webfonts-dir> <out.ttf>\n")
        return 2

    srcdir, out = argv[1], argv[2]

    # recalcBBoxes=False for the reason strip-fonts.py gives: a recalculated
    # bbox shifts glyphs whose stored xMin disagrees with the hmtx bearing.
    base = TTFont(os.path.join(srcdir, BASE),
                  recalcBBoxes=False, recalcTimestamp=False)

    # codepoint -> the outline it must still draw when we are done
    base_shapes = glyph_shapes(base)
    want = {cp: base_shapes[name]
            for cp, name in dict(base.getBestCmap()).items()}
    print("%s: %d codepoints" % (BASE, len(want)))

    for tag, name in DONORS:
        donor = TTFont(os.path.join(srcdir, name),
                       recalcBBoxes=False, recalcTimestamp=False)
        cps, glyphs = merge_donor(base, donor, tag, want)
        print("%s: +%d codepoints, +%d glyphs" % (name, cps, glyphs))

    base.save(out)

    check = TTFont(out, recalcBBoxes=False, recalcTimestamp=False)
    cmap = dict(check.getBestCmap())
    shapes = glyph_shapes(check)

    missing = [cp for cp in want if cp not in cmap]
    moved = [cp for cp in want
             if cp in cmap and shapes[cmap[cp]] != want[cp]]
    if missing or moved:
        os.unlink(out)
        raise SystemExit("%s: %d codepoints lost, %d outlines changed"
                         % (out, len(missing), len(moved)))

    print("%s: %d codepoints, %d glyphs, %d bytes"
          % (out, len(cmap), len(check.getGlyphOrder()), os.path.getsize(out)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
