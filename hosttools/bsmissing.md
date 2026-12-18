# browserscore.dev: what libcss answers false

Generated offline by `hosttools/bsprobes.mjs` + `hosttools/bstest.exe` --
the same `css_supports()` call `CSS.supports()` makes, so these are the
answers the device gives.

Probe totals (rows, so a property listed by two specs counts twice):
properties 265/702, property values 1094/3906, selectors 108/354 --
1467 of 4962. By unique name, 180 of 590 properties are known.

## Missing properties

The count is how many suite probes the property carries -- itself plus its
value tests. browserscore short-circuits every value test of an unsupported
property (`supports/src/types/css/value.js`), so that whole number is what
implementing the property unlocks.

probes | property | spec(s)
---: | --- | ---
78 | `position-try` | css-anchor-position-1
73 | `position-try-fallbacks` | css-anchor-position-1
62 | `position-area` | css-anchor-position-1
43 | `text-overflow` | css-ui-3, css-ui-4
37 | `border-image-slice` | css-backgrounds-3
27 | `background-position-block` | css-backgrounds-4
27 | `background-position-inline` | css-backgrounds-4
25 | `mask-repeat` | css-masking-1
23 | `border-image-width` | css-backgrounds-3
23 | `fill-repeat` | fill-stroke-3
23 | `stroke-repeat` | fill-stroke-3
22 | `offset-path` | motion-1
22 | `shape-outside` | css-shapes-1
21 | `border-image-repeat` | css-backgrounds-3
21 | `mask-border-repeat` | css-masking-1
21 | `text-decoration-skip` | css-text-decor-4
21 | `text-spacing` | css-text-4
19 | `text-box` | css-inline-3
18 | `animation-range` | scroll-animations-1
18 | `appearance` | css-forms-1, css-ui-4
16 | `border-limit` | css-borders-4
16 | `clip-path` | css-masking-1
16 | `font-size-adjust` | css-fonts-3, css-fonts-5
16 | `row-rule-width` | css-gaps-1
16 | `rule-width` | css-gaps-1
16 | `transition-timing-function` | css-easing-1, css-transitions-1
16 | `voice-pitch` | css-speech-1
16 | `voice-range` | css-speech-1
15 | `backdrop-filter` | filter-effects-2
15 | `color-scheme` | css-color-adjust-1
15 | `filter` | filter-effects-1
15 | `margin-trim` | css-box-4
14 | `contain` | css-contain-1, css-contain-2
14 | `mask-position` | css-masking-1
14 | `row-rule-style` | css-gaps-1
14 | `rule-style` | css-gaps-1
13 | `animation-range-end` | scroll-animations-1
13 | `animation-range-start` | scroll-animations-1
13 | `font-variant-numeric` | css-fonts-3
13 | `offset` | motion-1
13 | `overscroll-behavior` | css-overscroll-1
13 | `row-rule` | css-gaps-1
13 | `row-rule-color` | css-gaps-1
13 | `rule` | css-gaps-1
13 | `rule-color` | css-gaps-1
13 | `scroll-padding` | css-scroll-snap-1
13 | `text-autospace` | css-text-4
12 | `animation-timing-function` | css-animations-1
12 | `font-variant-east-asian` | css-fonts-3
12 | `font-variant-ligatures` | css-fonts-3
12 | `grid` | css-grid-1, css-grid-3
12 | `mask-size` | css-masking-1
12 | `touch-action` | compat, pointerevents1, pointerevents3
11 | `font-variant-alternates` | css-fonts-4
11 | `line-fit-edge` | css-inline-3
11 | `rotate` | css-transforms-2
11 | `scroll-timeline` | scroll-animations-1
11 | `shape-inside` | css-shapes-2
11 | `text-box-edge` | css-inline-3
11 | `text-emphasis-style` | css-text-decor-3
11 | `text-underline-position` | css-text-decor-3, css-text-decor-4
11 | `view-timeline` | scroll-animations-1
10 | `border-image` | css-backgrounds-3
10 | `dominant-baseline` | css-inline-3
10 | `font-stretch` | css-fonts-3
10 | `font-synthesis` | css-fonts-3, css-fonts-4
10 | `hanging-punctuation` | css-text-3
10 | `image-resolution` | css-images-4
10 | `masonry-auto-flow` | css-grid-3
10 | `rest` | css-speech-1
10 | `stroke-dash-justify` | fill-stroke-3
10 | `stroke-linejoin` | fill-stroke-3
10 | `text-decoration-skip-self` | css-text-decor-4
9 | `alignment-baseline` | css-inline-3
9 | `fill-image` | fill-stroke-3
9 | `fill-size` | fill-stroke-3
9 | `font-feature-settings` | css-fonts-3, css-fonts-4
9 | `image-orientation` | css-images-3
9 | `mask-border-width` | css-masking-1
9 | `mask-clip` | css-masking-1
9 | `position-visibility` | css-anchor-position-1
9 | `scroll-margin` | css-scroll-snap-1
9 | `shape-subtract` | svg2-text
9 | `speak-as` | css-speech-1
9 | `stroke-image` | fill-stroke-3
9 | `stroke-size` | fill-stroke-3
9 | `text-align-all` | css-text-3, css-text-4
9 | `text-align-last` | css-text-3
9 | `text-wrap` | css-text-4
9 | `vector-effect` | svg2-coords
9 | `voice-volume` | css-speech-1
8 | `baseline-shift` | css-inline-3
8 | `block-step` | css-rhythmic-1
8 | `border-image-outset` | css-backgrounds-3
8 | `font-variant-caps` | css-fonts-3
8 | `mask-border` | css-masking-1
8 | `mask-origin` | css-masking-1
8 | `reading-flow` | css-display-4
8 | `rest-after` | css-speech-1
8 | `rest-before` | css-speech-1
8 | `stroke-dasharray` | fill-stroke-3
8 | `text-decoration-fill` | svg2-text
8 | `text-decoration-stroke` | svg2-text
8 | `text-justify` | css-text-3, css-text-4
8 | `text-spacing-trim` | css-text-4
8 | `voice-rate` | css-speech-1
8 | `wrap-flow` | css-exclusions-1
7 | `box-shadow` | css-backgrounds-3
7 | `box-snap` | css-line-grid-1
7 | `fill-origin` | fill-stroke-3
7 | `initial-letter-align` | css-inline-3
7 | `initial-letter-wrap` | css-inline-3
7 | `inset-block` | css-logical-1, css-position-3
7 | `inset-inline` | css-logical-1, css-position-3
7 | `mask-border-slice` | css-masking-1
7 | `nav-down` | css-ui-4
7 | `nav-left` | css-ui-4
7 | `nav-right` | css-ui-4
7 | `nav-up` | css-ui-4
7 | `overflow-clip-margin` | css-overflow-3
7 | `overflow-clip-margin-block` | css-overflow-4
7 | `overflow-clip-margin-block-end` | css-overflow-4
7 | `overflow-clip-margin-block-start` | css-overflow-4
7 | `overflow-clip-margin-bottom` | css-overflow-4
7 | `overflow-clip-margin-inline` | css-overflow-4
7 | `overflow-clip-margin-inline-end` | css-overflow-4
7 | `overflow-clip-margin-inline-start` | css-overflow-4
7 | `overflow-clip-margin-left` | css-overflow-4
7 | `overflow-clip-margin-right` | css-overflow-4
7 | `overflow-clip-margin-top` | css-overflow-4
7 | `resize` | css-ui-3, css-ui-4
7 | `ruby-position` | css-ruby-1
7 | `stroke-origin` | fill-stroke-3
7 | `text-group-align` | css-text-4
7 | `view-timeline-inset` | scroll-animations-1
7 | `voice-balance` | css-speech-1
7 | `white-space-collapse` | css-text-4
7 | `white-space-trim` | css-text-4
7 | `wrap-after` | css-text-4
7 | `wrap-before` | css-text-4
6 | `contain-intrinsic-size` | css-sizing-4
6 | `container` | css-contain-3
6 | `counter-set` | css-lists-3
6 | `dynamic-range-limit` | css-color-hdr-1
6 | `fill-position` | fill-stroke-3
6 | `hyphenate-limit-last` | css-text-4
6 | `image-rendering` | css-images-3
6 | `initial-letter` | css-inline-3
6 | `line-break` | css-text-3
6 | `link-parameters` | css-link-params-1
6 | `mask-border-outset` | css-masking-1
6 | `math-depth` | mathml-core
6 | `offset-anchor` | motion-1
6 | `offset-position` | motion-1
6 | `offset-rotate` | motion-1
6 | `overflow-block` | css-overflow-3
6 | `overflow-inline` | css-overflow-3
6 | `paint-order` | svg2-painting
6 | `perspective-origin` | css-transforms-2
6 | `position-try-order` | css-anchor-position-1
6 | `scroll-timeline-axis` | scroll-animations-1
6 | `slider-orientation` | css-forms-1
6 | `stroke-position` | fill-stroke-3
6 | `text-decoration-skip-spaces` | css-text-decor-4
6 | `text-shadow` | css-text-decor-3, css-text-decor-4
6 | `user-select` | css-ui-4
6 | `view-timeline-axis` | scroll-animations-1
6 | `voice-stress` | css-speech-1
6 | `word-break` | css-text-3, css-text-4
6 | `word-space-transform` | css-text-4
5 | `all` | css-cascade-3, css-cascade-4, css-cascade-5
5 | `anchor-scope` | css-anchor-position-1
5 | `animation-composition` | css-animations-2
5 | `animation-duration` | css-animations-1, css-animations-2
5 | `animation-timeline` | css-animations-2
5 | `block-step-align` | css-rhythmic-1
5 | `caret` | css-ui-4
5 | `caret-shape` | css-ui-4
5 | `contain-intrinsic-block-size` | css-sizing-4
5 | `contain-intrinsic-height` | css-sizing-4
5 | `contain-intrinsic-inline-size` | css-sizing-4
5 | `contain-intrinsic-width` | css-sizing-4
5 | `cx` | svg2-geometry
5 | `cy` | svg2-geometry
5 | `flood-opacity` | filter-effects-1
5 | `flow-into` | css-regions-1
5 | `font-palette` | css-fonts-4
5 | `font-variant-emoji` | css-fonts-4
5 | `hyphenate-limit-chars` | css-text-4
5 | `inset-block-end` | css-logical-1, css-position-3
5 | `inset-block-start` | css-logical-1, css-position-3
5 | `inset-inline-end` | css-logical-1, css-position-3
5 | `inset-inline-start` | css-logical-1, css-position-3
5 | `mask-composite` | css-masking-1
5 | `mask-mode` | css-masking-1
5 | `min-intrinsic-sizing` | css-sizing-4
5 | `object-view-box` | css-images-5
5 | `ruby-align` | css-ruby-1
5 | `rx` | svg2-geometry
5 | `ry` | svg2-geometry
5 | `scale` | css-transforms-2
5 | `scroll-padding-block` | css-scroll-snap-1
5 | `scroll-padding-inline` | css-scroll-snap-1
5 | `scroll-timeline-name` | scroll-animations-1
5 | `scrollbar-gutter` | css-overflow-3
5 | `shape-image-threshold` | css-shapes-1
5 | `shape-rendering` | svg2-painting
5 | `text-box-trim` | css-inline-3
5 | `text-emphasis-position` | css-text-decor-3
5 | `text-rendering` | svg2-painting
5 | `text-wrap-style` | css-text-4
5 | `transition-property` | css-transitions-1
5 | `translate` | css-transforms-2
5 | `view-timeline-name` | scroll-animations-1
5 | `view-transition-group` | css-view-transitions-2
5 | `will-change` | css-will-change-1
5 | `x` | svg2-geometry
5 | `y` | svg2-geometry
5 | `zoom` | css-viewport-1
4 | `anchor-name` | css-anchor-position-1
4 | `background-origin` | css-backgrounds-3
4 | `baseline-source` | css-inline-3
4 | `block-ellipsis` | css-overflow-3
4 | `block-step-round` | css-rhythmic-1
4 | `block-step-size` | css-rhythmic-1
4 | `border-block` | css-logical-1
4 | `border-block-end` | css-logical-1
4 | `border-block-start` | css-logical-1
4 | `border-end-end-radius` | css-logical-1
4 | `border-end-start-radius` | css-logical-1
4 | `border-inline` | css-logical-1
4 | `border-inline-end` | css-logical-1
4 | `border-inline-start` | css-logical-1
4 | `border-start-end-radius` | css-logical-1
4 | `border-start-start-radius` | css-logical-1
4 | `color-interpolation` | svg2-painting
4 | `color-interpolation-filters` | filter-effects-1
4 | `color-rendering` | svg2-painting
4 | `column-rule-break` | css-gaps-1
4 | `column-wrap` | css-multicol-2
4 | `container-name` | css-contain-3
4 | `container-type` | css-contain-3
4 | `content-visibility` | css-contain-2
4 | `fill-break` | fill-stroke-3
4 | `font-kerning` | css-fonts-3
4 | `font-synthesis-style` | css-fonts-4
4 | `font-variant-position` | css-fonts-3
4 | `font-variation-settings` | css-fonts-4
4 | `forced-color-adjust` | css-color-adjust-1
4 | `hyphens` | css-text-3
4 | `line-height-step` | css-rhythmic-1
4 | `line-snap` | css-line-grid-1
4 | `margin-break` | css-break-4
4 | `outline-offset` | css-ui-3
4 | `overscroll-behavior-block` | css-overscroll-1
4 | `overscroll-behavior-inline` | css-overscroll-1
4 | `overscroll-behavior-x` | css-overscroll-1
4 | `overscroll-behavior-y` | css-overscroll-1
4 | `r` | svg2-geometry
4 | `reading-order` | css-display-4
4 | `row-rule-break` | css-gaps-1
4 | `ruby-merge` | css-ruby-1
4 | `rule-break` | css-gaps-1
4 | `scroll-marker-group` | css-overflow-5
4 | `scrollbar-width` | css-scrollbars-1
4 | `shape-margin` | css-shapes-1
4 | `shape-padding` | css-shapes-2
4 | `spatial-navigation-action` | css-nav-1
4 | `stroke-align` | fill-stroke-3
4 | `stroke-break` | fill-stroke-3
4 | `stroke-dashoffset` | fill-stroke-3
4 | `stroke-linecap` | fill-stroke-3
4 | `stroke-width` | fill-stroke-3
4 | `text-anchor` | svg2-text
4 | `text-combine-upright` | css-writing-modes-3, css-writing-modes-4
4 | `text-decoration-inset` | css-text-decor-4
4 | `text-decoration-trim` | css-text-decor-4
4 | `text-orientation` | css-writing-modes-3
4 | `text-size-adjust` | css-size-adjust-1
4 | `text-underline-offset` | css-text-decor-4
4 | `timeline-scope` | scroll-animations-1
4 | `transform-box` | css-transforms-1
4 | `transition-duration` | css-transitions-1
4 | `view-transition-class` | css-view-transitions-2
4 | `view-transition-name` | css-view-transitions-1, css-view-transitions-2
4 | `word-wrap` | css-text-3
3 | `animation-delay` | css-animations-1
3 | `backface-visibility` | css-transforms-2
3 | `block-step-insert` | css-rhythmic-1
3 | `border-image-source` | css-backgrounds-3
3 | `box-decoration-break` | css-break-3
3 | `caret-color` | css-ui-3
3 | `clip-rule` | css-masking-1
3 | `column-height` | css-multicol-2
3 | `column-rule-outset` | css-gaps-1
3 | `continue` | css-overflow-3
3 | `d` | svg2-paths
3 | `field-sizing` | css-ui-4
3 | `fill-rule` | fill-stroke-3
3 | `flood-color` | filter-effects-1
3 | `flow-from` | css-regions-1
3 | `font-language-override` | css-fonts-4
3 | `font-optical-sizing` | css-fonts-4
3 | `font-synthesis-small-caps` | css-fonts-4
3 | `font-synthesis-weight` | css-fonts-4
3 | `hyphenate-character` | css-text-4
3 | `hyphenate-limit-lines` | css-text-4
3 | `hyphenate-limit-zone` | css-text-4
3 | `inline-sizing` | css-inline-3
3 | `input-security` | css-ui-4
3 | `interpolate-size` | css-values-5
3 | `isolation` | css-composition-1
3 | `lighting-color` | filter-effects-1
3 | `line-grid` | css-line-grid-1
3 | `margin-block` | css-logical-1
3 | `margin-inline` | css-logical-1
3 | `marker` | svg2-painting
3 | `marker-end` | svg2-painting
3 | `marker-mid` | svg2-painting
3 | `marker-side` | css-lists-3
3 | `marker-start` | svg2-painting
3 | `mask-border-source` | css-masking-1
3 | `mask-type` | css-masking-1
3 | `math-shift` | mathml-core
3 | `math-style` | mathml-core
3 | `max-lines` | css-overflow-3
3 | `offset-distance` | motion-1
3 | `overflow-anchor` | css-scroll-anchoring-1
3 | `padding-block` | css-logical-1
3 | `padding-inline` | css-logical-1
3 | `page` | css-page-3
3 | `perspective` | css-transforms-2
3 | `position-anchor` | css-anchor-position-1
3 | `print-color-adjust` | css-color-adjust-1
3 | `region-fragment` | css-regions-1
3 | `row-rule-outset` | css-gaps-1
3 | `ruby-overhang` | css-ruby-1
3 | `rule-outset` | css-gaps-1
3 | `rule-paint-order` | css-gaps-1
3 | `scroll-behavior` | cssom-view-1
3 | `scroll-margin-block` | css-scroll-snap-1
3 | `scroll-margin-inline` | css-scroll-snap-1
3 | `scroll-padding-block-end` | css-scroll-snap-1
3 | `scroll-padding-block-start` | css-scroll-snap-1
3 | `scroll-padding-bottom` | css-scroll-snap-1
3 | `scroll-padding-inline-end` | css-scroll-snap-1
3 | `scroll-padding-inline-start` | css-scroll-snap-1
3 | `scroll-padding-left` | css-scroll-snap-1
3 | `scroll-padding-right` | css-scroll-snap-1
3 | `scroll-padding-top` | css-scroll-snap-1
3 | `scroll-snap-stop` | css-scroll-snap-1
3 | `scroll-start-target` | css-scroll-snap-2
3 | `scroll-target-group` | css-overflow-5
3 | `scrollbar-color` | css-scrollbars-1
3 | `spatial-navigation-contain` | css-nav-1
3 | `spatial-navigation-function` | css-nav-1
3 | `stop-opacity` | svg2-pservers
3 | `stroke-dash-corner` | fill-stroke-3
3 | `tab-size` | css-text-3
3 | `text-decoration-skip-box` | css-text-decor-4
3 | `text-decoration-skip-ink` | css-text-decor-4
3 | `text-wrap-mode` | css-text-4
3 | `transform-style` | css-transforms-2
3 | `transition-behavior` | css-transitions-2
3 | `transition-delay` | css-transitions-1
3 | `voice-duration` | css-speech-1
3 | `wrap-inside` | css-text-4
3 | `wrap-through` | css-exclusions-1
2 | `border-block-color` | css-logical-1
2 | `border-block-end-color` | css-logical-1
2 | `border-block-end-style` | css-logical-1
2 | `border-block-end-width` | css-logical-1
2 | `border-block-start-color` | css-logical-1
2 | `border-block-start-style` | css-logical-1
2 | `border-block-start-width` | css-logical-1
2 | `border-block-style` | css-logical-1
2 | `border-block-width` | css-logical-1
2 | `border-inline-color` | css-logical-1
2 | `border-inline-end-color` | css-logical-1
2 | `border-inline-end-style` | css-logical-1
2 | `border-inline-end-width` | css-logical-1
2 | `border-inline-start-color` | css-logical-1
2 | `border-inline-start-style` | css-logical-1
2 | `border-inline-start-width` | css-logical-1
2 | `border-inline-style` | css-logical-1
2 | `border-inline-width` | css-logical-1
2 | `fill-color` | fill-stroke-3
2 | `line-padding` | css-text-4
2 | `margin-block-end` | css-logical-1
2 | `margin-block-start` | css-logical-1
2 | `padding-block-end` | css-logical-1
2 | `padding-block-start` | css-logical-1
2 | `scroll-margin-block-end` | css-scroll-snap-1
2 | `scroll-margin-block-start` | css-scroll-snap-1
2 | `scroll-margin-bottom` | css-scroll-snap-1
2 | `scroll-margin-inline-end` | css-scroll-snap-1
2 | `scroll-margin-inline-start` | css-scroll-snap-1
2 | `scroll-margin-left` | css-scroll-snap-1
2 | `scroll-margin-right` | css-scroll-snap-1
2 | `scroll-margin-top` | css-scroll-snap-1
2 | `stop-color` | svg2-pservers
2 | `stroke-color` | fill-stroke-3
2 | `stroke-miterlimit` | fill-stroke-3
2 | `text-emphasis` | css-text-decor-3
2 | `text-emphasis-color` | css-text-decor-3
2 | `transition` | css-transitions-1
1 | `--*` | css-variables-1
1 | `border-<side>-radius` | css-borders-4
1 | `border-clip` | css-borders-4
1 | `border-shape` | css-borders-4

## Missing selectors

- `::picker(select))
`  (css-forms-1)
- `::picker-icon)
`  (css-forms-1)
- `::checkmark)
`  (css-forms-1)
- `::thumb)
`  (css-forms-1)
- `::track)
`  (css-forms-1)
- `::fill)
`  (css-forms-1)
- `::field-text)
`  (css-forms-1)
- `::clear-icon)
`  (css-forms-1)
- `::step-control)
`  (css-forms-1)
- `::step-up)
`  (css-forms-1)
- `::step-down)
`  (css-forms-1)
- `::field-component)
`  (css-forms-1)
- `::field-separator)
`  (css-forms-1)
- `::color-swatch)
`  (css-forms-1)
- `:low-value)
`  (css-forms-1)
- `:high-value)
`  (css-forms-1)
- `:optimal-value)
`  (css-forms-1)
- `::highlight(example-highlight))
`  (css-highlight-api-1)
- `::column)
`  (css-multicol-2)
- `&)
`  (css-nesting-1)
- `::scroll-button(*))
`  (css-overflow-5)
- `::scroll-marker)
`  (css-overflow-5)
- `::scroll-marker-group)
`  (css-overflow-5)
- `:target-current)
`  (css-overflow-5)
- `::first-letter::prefix)
`  (css-pseudo-4)
- `::first-letter::suffix)
`  (css-pseudo-4)
- `::selection)
`  (css-pseudo-4)
- `::search-text)
`  (css-pseudo-4)
- `::target-text)
`  (css-pseudo-4)
- `::spelling-error)
`  (css-pseudo-4)
- `::grammar-error)
`  (css-pseudo-4)
- `::marker)
`  (css-pseudo-4)
- `::file-selector-button)
`  (css-pseudo-4)
- `::details-content)
`  (css-pseudo-4)
- `:host)
`  (css-scoping-1)
- `:host(*))
`  (css-scoping-1)
- `:host-context(*))
`  (css-scoping-1)
- `::slotted(*))
`  (css-scoping-1)
- `:has-slotted)
`  (css-scoping-1)
- `:snapped)
`  (css-scroll-snap-2)
- `:snapped-x)
`  (css-scroll-snap-2)
- `:snapped-y)
`  (css-scroll-snap-2)
- `:snapped-inline)
`  (css-scroll-snap-2)
- `:snapped-block)
`  (css-scroll-snap-2)
- `::view-transition)
`  (css-view-transitions-1)
- `::view-transition-group(*))
`  (css-view-transitions-1)
- `::view-transition-image-pair(*))
`  (css-view-transitions-1)
- `::view-transition-new(*))
`  (css-view-transitions-1)
- `::view-transition-old(*))
`  (css-view-transitions-1)
- `:active-view-transition)
`  (css-view-transitions-2)
- `:active-view-transition(--foo))
`  (css-view-transitions-2)
- `::view-transition-group(*.x))
`  (css-view-transitions-2)
- `::view-transition-image-pair(*.x))
`  (css-view-transitions-2)
- `::view-transition-old(*.x))
`  (css-view-transitions-2)
- `::view-transition-new(*.x))
`  (css-view-transitions-2)
- `::view-transition-group-children(*))
`  (css-view-transitions-2)
- `::backdrop)
`  (fullscreen)
- `:autofill)
`  (html)
- `:popover-open)
`  (html)
- `:state(checked))
`  (html)
- `*|html)
`  (selectors-3)
- `:nth-child())
`  (selectors-3)
- `:nth-last-child())
`  (selectors-3)
- `:nth-of-type())
`  (selectors-3)
- `:nth-last-of-type())
`  (selectors-3)
- `:blank)
`  (selectors-4)
- `:autofill)
`  (selectors-4)
- `:current)
`  (selectors-4)
- `:current(p, li, dt, dd))
`  (selectors-4)
- `:past)
`  (selectors-4)
- `:future)
`  (selectors-4)
- `:playing)
`  (selectors-4)
- `:paused)
`  (selectors-4)
- `:muted)
`  (selectors-4)
- `:volume-locked)
`  (selectors-4)
- `:seeking)
`  (selectors-4)
- `:buffering)
`  (selectors-4)
- `:stalled)
`  (selectors-4)
- `:modal)
`  (selectors-4)
- `:fullscreen)
`  (selectors-4)
- `:picture-in-picture)
`  (selectors-4)
- `:local-link)
`  (selectors-4)
- `:target-within)
`  (selectors-4)
- `:lang(zh, "*-hant"))
`  (selectors-4)
- `:defined)
`  (selectors-4)
- `:nth-child(-n+3 of li.important))
`  (selectors-4)
- `:nth-last-child(-n+3 of li.important))
`  (selectors-4)
- `:nth-col(even))
`  (selectors-4)
- `:nth-last-col(even))
`  (selectors-4)
- `[att^=val i])
`  (selectors-4)
- `[att*=val i])
`  (selectors-4)
- `[att$=val i])
`  (selectors-4)
- `[att^=val s])
`  (selectors-4)
- `[att*=val s])
`  (selectors-4)
- `[att$=val s])
`  (selectors-4)
- `:local-link(1))
`  (selectors-5)
- `:state(stuck))
`  (selectors-5)
- `label /for/ input)
`  (selectors-5)
- `::cue)
`  (webvtt)
- `::cue(span))
`  (webvtt)
- `::cue-region)
`  (webvtt)
- `::cue-region(span))
`  (webvtt)
- `:xr-overlay`  (webxr-dom-overlays-1)
