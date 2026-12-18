"""Register the third browserscore batch (2026-09-05): CSS Text Decoration 3
(text-underline-position, text-emphasis-*), Pointer Events (touch-action),
Color Adjust 1 (color-scheme), Scrollbars 1 (scrollbar-color), and the value
keywords the same batch adds to existing properties (two-value
background-repeat / mask-repeat with space and round, two-value display,
flex-basis intrinsic keywords, the `logical` shorthand keyword, break-*
recto/verso/region, outline-style auto, white-space break-spaces,
unicode-bidi isolate/isolate-override/plaintext, perspective(none)).

Parsers: parse/properties/textdecor.c and scheme.c (hand written). Select
side: select/properties/textdecor.c and scheme.c over the rare block.

Run once: python hosttools/addbatch3.py [--dry-run]
"""
from regprops import register
from addkw import add_keywords

add_keywords(['logical', 'pan-x', 'pan-y', 'pan-left', 'pan-right', 'pan-up',
              'pan-down', 'pinch-zoom', 'manipulation', 'light', 'dark',
              'under', 'from-font', 'over', 'filled', 'dot', 'double-circle',
              'triangle', 'sesame', 'recto', 'verso', 'region',
              'avoid-region', 'isolate-override', 'plaintext', 'ruby',
              'run-in', 'list-item'],
             'CSS Text Decoration 3, Pointer Events, Color Adjust, '
             'Scrollbars, Display 3, Break 3, Writing Modes 3 (addbatch3.py)')

textdecor = [
    dict(name='text-underline-position', select='shared', inherited=True),
    dict(name='text-emphasis-style', select='shared', inherited=True),
    dict(name='text-emphasis-color', select='shared', inherited=True),
    dict(name='text-emphasis-position', select='shared', inherited=True),
]
register(textdecor, 'CSS Text Decoration 3 (addbatch3.py)',
         select_file='textdecor.c')

shorthand = [
    dict(name='text-emphasis', code=False, select=None),
]
register(shorthand, 'text-emphasis shorthand (addbatch3.py)')

scheme = [
    dict(name='touch-action', select='shared'),
    dict(name='color-scheme', select='shared', inherited=True),
    dict(name='scrollbar-color', select='shared', inherited=True),
]
register(scheme, 'Pointer Events, Color Adjust 1, Scrollbars 1 (addbatch3.py)',
         select_file='scheme.c')
