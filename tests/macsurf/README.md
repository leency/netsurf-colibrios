# MacSurf CSS probe pages

Imported from [mplsllc/macsurf](https://github.com/mplsllc/macsurf) `tests/css`
(GPL v2, same licence as NetSurf).

32 visual probes, one per CSS feature. Flat HTML: no JS, no external CSS.
Every page's header states what a pass looks like; cards carry `PROBE <id>`
labels so screenshots line up 1:1 across rounds.

**Changed on import.** Five pages (`background_fixed`, `background_origin`,
`background_repeat`, `background_size`, `object_position`) did need the
network, despite their own README saying otherwise: they referenced
macintoshgarden.org's theme by absolute path
(`/themes/custom/platinum/images/logo.png`, `favicon-32.png`,
`/favicon-96x96.png`). Served from anywhere else those 404 and every probe box
renders empty, which reads as a background bug rather than a missing file.
They now point at `img/logo.png` and `img/favicon-32.png` here, written by
`mkimg.py`: both are asymmetric in both axes with a marked
top-left corner, because position, origin, repeat, size and crop are exactly
what a symmetric tile cannot show going wrong.

Also on import: 13 pages carried no `<meta charset>` while their em-dashes are
UTF-8, so they rendered as `â€"` -- correct for an unlabelled page, useless for
a probe. They all declare UTF-8 now. `min_height.html` case E laid its grid out
with the MacSurf-private `-macsurf-grid: 2`; the standard
`grid-template-columns: 1fr 1fr` sits beside it.

**Expectations that are wrong, not us.** Some EXPECT lines describe MacSurf's
behaviour rather than the spec's. Judge these against the spec:

- `background_repeat` R2-R4 say "centred by default". No `background-position`
  is set, so the initial `0% 0%` puts the tiles top-left.
- `grid_row` GR1 says GR1-3 lands in row 2 col 2. That cell is taken by the
  `span 2` item; auto-placement puts GR1-3 at row 1 col 3.
- `pseudo_content` A expects "★ Hello". The rule is `"\2605 "`, and the space
  after a hex escape is the escape's terminator, so the string is just "★".
- `word_break` WB7 says break-all "still wraps at spaces". It does not: with
  `word-break: break-all` a word is broken wherever the line fills ("s|ix").
- `transform_standard` / `transform_std` "vendor" boxes use the private
  `-macsurf-transform`; they are meant to stay put here.

Open `index.html` for the list:

    http://10.0.2.2:8000/macsurf/index.html

The probes cover backgrounds (fixed/origin/repeat/size), flex (column stretch,
intrinsic, survival), grid (alignment, areas, row placement), multicolumn,
inset, list-style types, min-height, object-position, pointer-events,
pseudo-content, quotes, sticky, inline SVG, table layout, text-overflow,
transforms, static transitions, word-break, word-spacing, z-index, and a
layout-survival page for hostile markup.
