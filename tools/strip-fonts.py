#!/usr/bin/env python3
"""Strip from the bundled faces everything the ColibriOS port never reads.

Three passes, all invisible in the rendered output:

`post` -> format 3.0
    Format 2.0 stores a name for every glyph -- 280 KB in emoji.ttf, 70 KB in
    sans.ttf, ~30 KB in each of the rest. FreeType only exposes them through
    FT_Get_Glyph_Name, and the port never calls it: every lookup goes through
    the cmap (fb_resolve_glyph() in frontends/kolibrios/font_freetype.c).
    Format 3.0 keeps italicAngle, underlinePosition and isFixedPitch and drops
    just the name array.

hinting -> gone
    No face sets use_bytecode (see the note in fb_font_init()), so every glyph
    is rendered with FT_LOAD_FORCE_AUTOHINT and the TrueType interpreter never
    runs. That makes the per-glyph instruction streams and the fpgm/prep/cvt
    tables that support them unreachable: ~1.3 MB across the bundle, most of it
    FreeSans, whose FontForge-generated instructions were tried twice and both
    times rendered worse than the auto-hinter.

GSUB, GDEF -> gone
    Substitution and glyph classification need a shaper to do anything, and the
    port links none. GPOS is kept -- see DEAD_LAYOUT_TABLES for why.

Outlines, cmap, advances, kerning and GPOS are untouched, so the
rasterised result is identical -- the script verifies that by tracing every
glyph before and after and refusing to finish if any outline moved.

This is not free to undo: re-enabling native hinting for a face means restoring
its file from git. Run it over the resource directory and the font library, so
use-font.sh installs stripped faces whichever family is selected:

    python tools/strip-fonts.py netsurf-all-3.11/netsurf/frontends/kolibrios/res/fonts \\
                                fonts/originals fonts/freesans

Idempotent: a face already stripped is reported and left alone.
"""

import os
import sys

from fontTools.ttLib import TTFont
from fontTools.pens.recordingPen import RecordingPen
from fontTools.ttLib.tables import ttProgram

# Tables that exist only to feed the bytecode interpreter or to cache its
# results at particular sizes. None of them mean anything to the auto-hinter.
HINT_TABLES = ("fpgm", "prep", "cvt ", "gasp", "hdmx", "LTSH", "VDMX")

# Layout tables that need a shaper to mean anything, and the port has none.
#
# GSUB is substitution: ligatures, Indic reordering, and in emoji.ttf the ZWJ
# and flag sequences -- 28 KB of lookups pointing at glyphs no codepoint can
# reach without one. GDEF classifies glyphs for the benefit of GSUB and GPOS.
#
# GPOS is deliberately NOT here. FT_Get_Kerning reads only the legacy `kern`
# table, so GPOS is inert today, but it is where DejaVu Serif keeps 2583 kerning
# pairs against the 1367 in `kern`, and modern families ship no `kern` at all.
# Dropping it would close that door; it stays until we decide about reading it.
DEAD_LAYOUT_TABLES = ("GSUB", "GDEF")


def glyph_shapes(font):
    """Traced outline per glyph, for the before/after check.

    Traced rather than compared as raw coordinates: what reaches the
    rasteriser is the outline after composites are resolved and after the
    stored bbox and the hmtx left side bearing have been reconciled, and a
    change there does not show up in the coordinate arrays at all.
    """
    glyphset = font.getGlyphSet()
    shapes = {}

    for name in glyphset.keys():
        pen = RecordingPen()
        glyphset[name].draw(pen)
        shapes[name] = pen.value

    return shapes


def has_instructions(font):
    if "glyf" not in font:
        return False

    glyf = font["glyf"]
    for name in glyf.keys():
        glyph = glyf[name]
        glyph.expand(glyf)
        if hasattr(glyph, "program") and \
           len(glyph.program.getBytecode()) > 0:
            return True

    return False


def drop_hinting(font):
    """Empty every glyph program and remove the tables that supported them."""
    if "glyf" in font:
        glyf = font["glyf"]
        for name in glyf.keys():
            glyph = glyf[name]
            glyph.expand(glyf)
            if not hasattr(glyph, "program"):
                continue
            glyph.program = ttProgram.Program()
            glyph.program.fromBytecode(b"")

    for tag in HINT_TABLES:
        if tag in font:
            del font[tag]


def strip(path):
    # recalcBBoxes=False is load-bearing, not tidiness. Some faces here ship a
    # glyph bbox that disagrees with the outline by a unit, and the difference
    # between the stored xMin and the hmtx left side bearing is what shifts the
    # glyph when it is drawn -- recalculating the box silently moves those
    # glyphs. recalcTimestamp=False keeps head.modified stable so re-running
    # the script is a no-op in git as well as on disk.
    font = TTFont(path, recalcBBoxes=False, recalcTimestamp=False)

    post = font.get("post")
    needs_post = post is not None and post.formatType != 3.0
    needs_hints = any(tag in font for tag in HINT_TABLES) or \
                  has_instructions(font)
    needs_layout = any(tag in font for tag in DEAD_LAYOUT_TABLES)

    if not needs_post and not needs_hints and not needs_layout:
        return None

    before_shapes = glyph_shapes(font) if "glyf" in font else {}

    if needs_post:
        # Pin the glyph order onto the font before the names go away: it is
        # what glyf/loca/hmtx are indexed by, and with a 3.0 post there is
        # nothing left to recover it from.
        font.setGlyphOrder(font.getGlyphOrder())
        post.formatType = 3.0
        for attr in ("extraNames", "mapping"):
            if hasattr(post, attr):
                delattr(post, attr)

    if needs_hints:
        drop_hinting(font)

    for tag in DEAD_LAYOUT_TABLES:
        if tag in font:
            del font[tag]

    before = os.path.getsize(path)
    font.save(path)
    after = os.path.getsize(path)

    # The whole claim of this script is that rendering does not change, so
    # check it rather than assert it: same glyphs, same outlines.
    check = TTFont(path, recalcBBoxes=False, recalcTimestamp=False)
    if "glyf" in check:
        after_shapes = glyph_shapes(check)
        if set(after_shapes) != set(before_shapes):
            raise SystemExit("%s: glyph set changed" % path)
        for name, shape in before_shapes.items():
            if after_shapes[name] != shape:
                raise SystemExit("%s: outline of %s changed" % (path, name))

    return before, after


def main(argv):
    if len(argv) < 2:
        sys.stderr.write("usage: strip-fonts.py <dir-or-ttf> ...\n")
        return 2

    targets = []
    for arg in argv[1:]:
        if os.path.isdir(arg):
            targets += [os.path.join(arg, f)
                        for f in sorted(os.listdir(arg))
                        if f.lower().endswith(".ttf")]
        else:
            targets.append(arg)

    saved = 0
    for path in targets:
        result = strip(path)
        if result is None:
            print("%-58s already stripped" % path)
            continue
        before, after = result
        saved += before - after
        print("%-58s %7d -> %7d  (-%d)" % (path, before, after,
                                           before - after))

    print("saved %d bytes (%.1f KB)" % (saved, saved / 1024.0))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
