"""CSS Fonts 3/4 -- register the font-variant longhands, the OpenType
settings properties, font-size-adjust, font-language-override and
font-palette, plus the font-synthesis shorthand.

All of them are inherited. Storage is the rare block of the computed style
(select/properties/fonts.c); the parse side is parse/properties/fonts.c,
which also replaces the generated two-keyword `font-variant` with the
CSS Fonts 4 shorthand.

The keywords the grammars need are appended ahead of the named colours.

Run once: python hosttools/addfonts.py [--dry-run]
"""
import re
import sys
from regprops import register
from addprops import Edits, wrap_names

KEYWORDS = [
    'weight', 'style', 'light', 'dark', 'on', 'off', 'ruby',
    'caption', 'menu', 'icon', 'message-box', 'small-caption', 'status-bar',
    'ex-height', 'cap-height', 'ch-width', 'ic-width', 'ic-height',
    'contextual', 'no-contextual', 'ordinal', 'historical-forms',
    'stylistic', 'styleset', 'character-variant', 'swash', 'ornaments',
    'annotation',
    'common-ligatures', 'no-common-ligatures', 'discretionary-ligatures',
    'no-discretionary-ligatures', 'historical-ligatures',
    'no-historical-ligatures',
    'lining-nums', 'oldstyle-nums', 'proportional-nums', 'tabular-nums',
    'diagonal-fractions', 'stacked-fractions', 'slashed-zero',
    'jis78', 'jis83', 'jis90', 'jis04', 'simplified', 'traditional',
    'full-width', 'proportional-width',
    'system-ui', 'ui-serif', 'ui-sans-serif', 'ui-monospace', 'ui-rounded',
    'math', 'fangsong', 'generic', 'xxx-large',
]


def add_keywords(keywords, tag):
    dry = '--dry-run' in sys.argv
    e = Edits(dry)
    ps_h = e.get('src/parse/propstrings.h')
    names = [k.upper().replace('-', '_') for k in keywords]
    missing = [(n, k) for n, k in zip(names, keywords)
               if re.search(r'\b%s\b' % n, ps_h) is None]
    if not missing:
        print('keywords already present')
        return
    e.sub('src/parse/propstrings.h',
          '\t/* Named colours */\n\tFIRST_COLOUR,',
          '\t/* %s */\n' % tag
          + wrap_names(n for n, _ in missing)
          + '\n\t/* Named colours */\n\tFIRST_COLOUR,')
    e.sub('src/parse/propstrings.c', '\tSMAP("aliceblue"),',
          ''.join('\tSMAP("%s"),\n' % k for _, k in missing)
          + '\tSMAP("aliceblue"),')
    e.commit()
    print('%d keywords added' % len(missing))


add_keywords(KEYWORDS, 'CSS Fonts 3/4 keywords (addfonts.py)')

props = [
    dict(name='font-size-adjust', select='shared', inherited=True),
    dict(name='font-variant-ligatures', select='shared', inherited=True),
    dict(name='font-variant-numeric', select='shared', inherited=True),
    dict(name='font-variant-east-asian', select='shared', inherited=True),
    dict(name='font-variant-alternates', select='shared', inherited=True),
    dict(name='font-feature-settings', select='shared', inherited=True),
    dict(name='font-variation-settings', select='shared', inherited=True),
    dict(name='font-language-override', select='shared', inherited=True),
    dict(name='font-palette', select='shared', inherited=True),
    dict(name='font-synthesis', code=False, select=None),
]

register(props, 'CSS Fonts 3/4 (addfonts.py)', select_file='fonts.c')
