"""Append value keywords to libcss's propstrings tables.

    python hosttools/addkw.py "tag" keyword [keyword ...]

Enum name = KEYWORD upper-cased with '-' -> '_'. Names already present are
skipped; strings are appended ahead of the named colours, whose block has
to stay contiguous.
"""
import re
import sys
from addprops import Edits, wrap_names


def add_keywords(keywords, tag):
    e = Edits(False)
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
    print('%d keywords added: %s' % (len(missing),
                                     ' '.join(k for _, k in missing)))


if __name__ == '__main__':
    add_keywords(sys.argv[2:], sys.argv[1])
