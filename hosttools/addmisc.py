"""Register the cheap-but-common properties of the 2026-09-05 audit follow-up:
CSS UI 3/4, Text 3, Will Change, Containment, Images 3, Backgrounds 3
longhands, Transitions/Animations timing longhands, Transforms 2 individual
properties, counter-set, and the word-wrap alias.

Parsers: parse/properties/{ui,timing,individual,border_image}.c (hand
written); counter-set comes from properties.gen; word-wrap reuses the
overflow-wrap parser. Select side: select/properties/{ui,timing,individual,
border_image,counter_set}.c over the rare block.

Run once: python hosttools/addmisc.py [--dry-run]
"""
import subprocess
import sys
from regprops import register
from addkw import add_keywords

add_keywords(['grab', 'grabbing', 'zoom-in', 'zoom-out', 'ellipsis', 'fade',
              'from-image', 'flip', 'scroll-position', 'paint', 'layout',
              'size', 'jump-start', 'jump-end', 'jump-none', 'jump-both',
              'image-set', 'z', 'inline-size'],
             'CSS UI 3/4, Containment, Images 3, Easing 1 (addmisc.py)')

ui = [
    dict(name='text-overflow', select='shared'),
    dict(name='outline-offset', select='shared',
         unit_mask='UNIT_MASK_OUTLINE_WIDTH'),
    dict(name='caret-color', select='shared', inherited=True),
    dict(name='will-change', select='shared'),
    dict(name='contain', select='shared'),
    dict(name='content-visibility', select='shared'),
    dict(name='tab-size', select='shared', inherited=True,
         unit_mask='UNIT_MASK_TAB_SIZE'),
    dict(name='image-orientation', select='shared', inherited=True,
         unit_mask='UNIT_MASK_IMAGE_ORIENTATION'),
]
register(ui, 'CSS UI 3/4, Text 3, Will Change, Containment, Images 3 '
             '(addmisc.py)', select_file='ui.c')

alias = [
    dict(name='word-wrap', handler='css__parse_overflow_wrap', proto=False,
         code=False, select=None),
]
register(alias, 'word-wrap, the overflow-wrap alias (addmisc.py)')

counters = [
    dict(name='counter-set', proto=False, select='shared'),
]
register(counters, 'CSS Lists 3 counter-set (addmisc.py)',
         select_file='counter_set.c')

border_image = [
    dict(name='border-image-source', select='shared'),
    dict(name='border-image-slice', select='shared'),
    dict(name='border-image-width', select='shared',
         unit_mask='UNIT_MASK_BORDER_IMAGE_WIDTH'),
    dict(name='border-image-outset', select='shared',
         unit_mask='UNIT_MASK_BORDER_IMAGE_OUTSET'),
    dict(name='border-image-repeat', select='shared'),
]
register(border_image, 'CSS Backgrounds 3 border-image longhands (addmisc.py)',
         select_file='border_image.c')

timing = [
    dict(name='transition-property', select='shared'),
    dict(name='transition-timing-function', select='shared'),
    dict(name='transition-delay', select='shared',
         unit_mask='UNIT_MASK_TRANSITION_DURATION'),
    dict(name='animation-duration', select='shared',
         unit_mask='UNIT_MASK_TRANSITION_DURATION'),
    dict(name='animation-timing-function', select='shared'),
    dict(name='animation-delay', select='shared',
         unit_mask='UNIT_MASK_TRANSITION_DURATION'),
]
register(timing, 'CSS Transitions 1 / Animations 1 timing longhands '
                 '(addmisc.py)', select_file='timing.c')

individual = [
    dict(name='translate', select='shared',
         unit_mask='UNIT_MASK_TRANSLATE'),
    dict(name='scale', select='shared'),
    dict(name='rotate', select='shared', unit_mask='UNIT_MASK_ROTATE'),
    dict(name='perspective', select='shared',
         unit_mask='UNIT_MASK_PERSPECTIVE'),
    dict(name='perspective-origin', select='shared',
         unit_mask='UNIT_MASK_TRANSFORM_ORIGIN'),
]
register(individual, 'CSS Transforms 2 individual properties (addmisc.py)',
         select_file='individual.c')
