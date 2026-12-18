"""Keyword-only CSS properties to add to libcss's parser.

The keyword lists are the SPEC's, not browserscore's samples: the suite tests
a handful of values per property and an engine that accepted only those would
be lying about the rest. Where a spec has grown values since CSS 2.1 the whole
current set is listed.

Ordering inside the table is the order the properties are appended in, which
is also the order of the CSS_PROP_ codes they get. Nothing depends on it.

Deliberately absent, and why:

  all                      A cascade-wide reset. Parsing it and dropping it
                           would claim support for something with real
                           semantics -- it needs the cascade, not a keyword
                           table.
  word-wrap                An alias of overflow-wrap, which libcss already
                           has. It wants the two-names-one-property treatment
                           (the mask-image precedent), not a property of its
                           own that does nothing.
  interpolate-size         Removed after measuring. A parse-only property is
                           only harmless while nothing GATES on it, and the
                           dangerous gate is the negated one: bbc.com carries
                           eight `@supports not (interpolate-size:
                           allow-keywords)` blocks holding the fixed height
                           its "More" menu falls back to on engines that
                           cannot animate to `auto`. We cannot. Claiming the
                           property turns that fallback off and the menu
                           loses its height. Before adding a property here,
                           grep the captured sheets in hosttools/*.css for
                           `@supports not (<name>`.
  hanging-punctuation     Two reasons. Its grammar is not keyword-only
                           (`none | [first || [force-end | allow-end] ||
                           last]`), so it does not belong in this table at
                           all -- it needs a hand-written parser through
                           regprops.py. And Firefox 128 does not implement
                           it (Safari does): it is absent from the 544 names
                           in content/handlers/css/fxprops.c, which is the
                           property surface we answer with. @supports reads
                           the parser, so adding it would have the engine
                           say yes where the UA we claim to be says no.
  transition-*, animation-*, filter, backdrop-filter, will-change,
  offset-*, view-transition-*, content-visibility, container-type
                           Held back deliberately: each is a candidate for a
                           real implementation with a performance cost to
                           weigh, and a no-op parser now would make that
                           decision look already taken.

Draft- and dead-spec properties (CSS Exclusions, Regions, Line Grid, Rhythmic
Sizing, Speech, Spatial Navigation, the CSS Gaps rule-* set) are not here
either: they are worth adding only as a deliberate choice, since nothing else
implements them.
"""


def _p(name, keywords, implemented=False, inherited=False):
    """One property.

    `implemented` means the select side is hand-written and must NOT be
    overwritten with a no-op: the generator still owns all the parse-side
    plumbing (which is the part whose ordering is dangerous) and the dispatch
    row, but leaves select/properties/<ident>.c alone. `inherited` is the last
    field of that dispatch row and only means anything once something is
    stored -- with a no-op cascade there is nothing to inherit.
    """
    ident = name.replace('-', '_')
    return {
        'name': name,
        'ident': ident,
        'enum': ident.upper(),
        'keywords': keywords,
        'implemented': implemented,
        'inherited': inherited,
    }


PROPERTIES = [
    # ---- CSS Text 3/4 ----------------------------------------------
    _p('text-align-last', ['auto', 'start', 'end', 'left', 'right', 'center',
                           'justify', 'match-parent']),
    # word-break and line-break are the two with a real implementation:
    # computed storage, and layout_line() honouring them. See
    # select/properties/word_break.c for what each keyword actually does
    # here -- `break-all` and `anywhere` break inside a word, the CJK-only
    # distinctions are stored and treated as `normal`.
    _p('word-break', ['normal', 'keep-all', 'break-all', 'break-word',
                      'manual', 'auto-phrase'],
       implemented=True, inherited=True),
    _p('line-break', ['auto', 'loose', 'normal', 'strict', 'anywhere'],
       implemented=True, inherited=True),
    _p('hyphens', ['none', 'manual', 'auto']),
    # `distribute` is the CSS Text 3 spelling `inter-character` replaced; the
    # spec keeps it as an alias a UA must still accept, and Firefox -- whose
    # property surface we answer with -- does. Both parse here.
    _p('text-justify', ['auto', 'inter-word', 'inter-character', 'none',
                        'distribute']),
    _p('text-wrap-mode', ['wrap', 'nowrap']),
    _p('text-wrap-style', ['auto', 'balance', 'stable', 'pretty']),
    _p('white-space-collapse', ['collapse', 'discard', 'preserve',
                                'preserve-breaks', 'preserve-spaces',
                                'break-spaces']),
    _p('text-group-align', ['none', 'start', 'end', 'left', 'right',
                            'center']),

    # ---- CSS Text Decoration 4 -------------------------------------
    _p('text-decoration-skip-ink', ['auto', 'none', 'all']),
    _p('text-decoration-skip-box', ['none', 'all']),

    # ---- CSS Writing Modes 4 ---------------------------------------
    _p('text-orientation', ['mixed', 'upright', 'sideways']),

    # ---- CSS Overflow 3/4 ------------------------------------------
    _p('overflow-block', ['visible', 'hidden', 'clip', 'scroll', 'auto']),
    _p('overflow-inline', ['visible', 'hidden', 'clip', 'scroll', 'auto']),
    _p('overflow-anchor', ['auto', 'none']),

    # ---- CSS Overscroll Behaviour 1 --------------------------------
    _p('overscroll-behavior-x', ['auto', 'contain', 'none']),
    _p('overscroll-behavior-y', ['auto', 'contain', 'none']),
    _p('overscroll-behavior-inline', ['auto', 'contain', 'none']),
    _p('overscroll-behavior-block', ['auto', 'contain', 'none']),

    # ---- CSS Scrollbars 1 ------------------------------------------
    _p('scrollbar-width', ['auto', 'thin', 'none']),

    # ---- CSS Scroll Snap 1 -----------------------------------------
    _p('scroll-snap-stop', ['normal', 'always']),

    # ---- CSS Compositing 1 -----------------------------------------
    _p('isolation', ['auto', 'isolate']),

    # ---- CSS Transforms 1/2 ----------------------------------------
    _p('transform-box', ['content-box', 'border-box', 'fill-box',
                         'stroke-box', 'view-box']),
    _p('transform-style', ['flat', 'preserve-3d']),
    _p('backface-visibility', ['visible', 'hidden']),

    # ---- CSS Fragmentation 3 ---------------------------------------
    _p('box-decoration-break', ['slice', 'clone']),

    # ---- CSS Backgrounds 3 -----------------------------------------
    _p('background-origin', ['border-box', 'padding-box', 'content-box']),

    # ---- CSS Fonts 3/4/5 -------------------------------------------
    _p('font-kerning', ['auto', 'normal', 'none']),
    _p('font-variant-caps', ['normal', 'small-caps', 'all-small-caps',
                             'petite-caps', 'all-petite-caps', 'titling-caps',
                             'unicase']),
    _p('font-variant-position', ['normal', 'sub', 'super']),
    _p('font-variant-emoji', ['normal', 'text', 'emoji', 'unicode']),
    _p('font-optical-sizing', ['auto', 'none']),
    _p('font-synthesis-weight', ['auto', 'none']),
    _p('font-synthesis-style', ['auto', 'none', 'oblique-only']),
    _p('font-synthesis-small-caps', ['auto', 'none']),
    _p('font-stretch', ['normal', 'ultra-condensed', 'extra-condensed',
                        'condensed', 'semi-condensed', 'semi-expanded',
                        'expanded', 'extra-expanded', 'ultra-expanded']),

    # ---- CSS Colour Adjust 1 ---------------------------------------
    _p('print-color-adjust', ['economy', 'exact']),
    _p('forced-color-adjust', ['auto', 'none', 'preserve-parent-color']),

    # ---- CSS Masking 1 / SVG 2 -------------------------------------
    _p('mask-type', ['luminance', 'alpha']),
    _p('clip-rule', ['nonzero', 'evenodd']),
    _p('fill-rule', ['nonzero', 'evenodd']),
    _p('text-anchor', ['start', 'middle', 'end']),

    # ---- CSS Inline 3 ----------------------------------------------
    _p('dominant-baseline', ['auto', 'text-bottom', 'alphabetic',
                             'ideographic', 'middle', 'central',
                             'mathematical', 'hanging', 'text-top']),
    _p('alignment-baseline', ['baseline', 'text-bottom', 'alphabetic',
                              'ideographic', 'middle', 'central',
                              'mathematical', 'text-top']),
    _p('baseline-source', ['auto', 'first', 'last']),
    _p('text-box-trim', ['none', 'trim-start', 'trim-end', 'trim-both']),

    # ---- CSS UI 4 --------------------------------------------------
    _p('user-select', ['auto', 'text', 'none', 'contain', 'all']),
    _p('resize', ['none', 'both', 'horizontal', 'vertical', 'block',
                  'inline']),
    _p('caret-shape', ['auto', 'bar', 'block', 'underscore']),
    _p('field-sizing', ['fixed', 'content']),
    _p('input-security', ['auto', 'none']),
    _p('appearance', ['none', 'auto', 'base', 'textfield', 'menulist-button',
                      'searchfield', 'textarea', 'push-button',
                      'slider-horizontal', 'checkbox', 'radio',
                      'square-button', 'menulist', 'listbox', 'meter',
                      'progress-bar', 'button']),

    # ---- CSS Images 3 ----------------------------------------------
    _p('image-rendering', ['auto', 'smooth', 'high-quality', 'crisp-edges',
                           'pixelated']),

    # ---- CSS Ruby 1 ------------------------------------------------
    _p('ruby-align', ['start', 'center', 'space-between', 'space-around']),
    _p('ruby-overhang', ['auto', 'none']),
    _p('ruby-merge', ['separate', 'collapse', 'auto']),

    # ---- CSS Lists 3 -----------------------------------------------
    _p('marker-side', ['match-self', 'match-parent']),

    # ---- MathML Core -----------------------------------------------
    _p('math-style', ['normal', 'compact']),
    _p('math-shift', ['normal', 'compact']),
]
