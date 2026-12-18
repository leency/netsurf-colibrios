"""CSS Masking 1 -- register the mask-* longhands and clip-path.

Every mask longhand is a comma-separated list, one entry per mask layer
(CSS Masking 1 section 7, layering exactly as CSS Backgrounds 3 section
2.3), and each cascades on its own. Their storage is the on-demand rare
block of the computed style (select/properties/mask.c).

`mask-image` keeps its existing name and single-image opcode (the fetch
wiring for the masked-icon idiom reads it) and additionally expands to
`-libcss-mask-images`, the full list. The `-libcss` prefix keeps that
internal spelling out of the CSSOM property list.

Twelve keywords the masking and shape grammars need are appended to the
propstrings tables ahead of the named colours by the same script.

Run once: python hosttools/addmask.py [--dry-run]
"""
import re
import sys
from regprops import register
from addprops import Edits, wrap_names

KEYWORDS = ['margin-box', 'no-clip', 'match-source', 'add', 'subtract',
            'intersect', 'exclude', 'polygon', 'path', 'round', 'at', 'space']


def add_keywords():
    dry = '--dry-run' in sys.argv
    e = Edits(dry)
    ps_h = e.get('src/parse/propstrings.h')
    names = [k.upper().replace('-', '_') for k in KEYWORDS]
    missing = [(n, k) for n, k in zip(names, KEYWORDS)
               if re.search(r'\b%s\b' % n, ps_h) is None]
    if not missing:
        print('keywords already present')
        return
    e.sub('src/parse/propstrings.h',
          '\t/* Named colours */\n\tFIRST_COLOUR,',
          '\t/* CSS Masking 1 and CSS Shapes 1 keywords (addmask.py). */\n'
          + wrap_names(n for n, _ in missing)
          + '\n\t/* Named colours */\n\tFIRST_COLOUR,')
    e.sub('src/parse/propstrings.c', '\tSMAP("aliceblue"),',
          ''.join('\tSMAP("%s"),\n' % k for _, k in missing)
          + '\tSMAP("aliceblue"),')
    e.commit()
    print('%d keywords added' % len(missing))


add_keywords()

props = [
    dict(name='-libcss-mask-images', ident='mask_images', select='shared'),
    dict(name='mask-mode', select='shared'),
    dict(name='mask-repeat', select='shared'),
    dict(name='mask-position', select='shared',
         unit_mask='UNIT_MASK_BACKGROUND_POSITION'),
    dict(name='mask-clip', select='shared'),
    dict(name='mask-origin', select='shared'),
    dict(name='mask-size', select='shared',
         unit_mask='UNIT_MASK_BACKGROUND_SIZE'),
    dict(name='mask-composite', select='shared'),
    dict(name='clip-path', select='shared',
         unit_mask='(UNIT_LENGTH | UNIT_PCT)'),
]

register(props, 'CSS Masking 1 (addmask.py)', select_file='mask.c')
