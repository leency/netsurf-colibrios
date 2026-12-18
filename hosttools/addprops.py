#!/usr/bin/env python3
"""Add keyword-only CSS properties to libcss, parse side only.

A keyword property touches eleven files whose orders have to agree with each
other -- the propstrings enum with the stringmap, the parse handler table with
both, the CSS_PROP_ enum with the select dispatch table -- and getting one of
them out of step misparses a *different* property than the one being added.
Doing that by hand a hundred times is not a plan, so the edits are made here
from one table.

Everything is APPENDED: new keywords go immediately before FIRST_COLOUR (the
named-colour block has to stay contiguous, see propstrings.h), new properties
just before LAST_PROP, new handlers at the end of the handler table, new
CSS_PROP_ at the end of its enum, new dispatch rows at the end of theirs. No
existing index moves, so nothing that already works can be disturbed.

What is deliberately NOT done: computed-style storage. These properties parse
and then cascade into a no-op. `css_computed_style` is 672 bytes and its `i`
block is compared with memcmp on every arena lookup; a hundred more enums is
eleven more words on every element for values nothing in the layout reads
today. When a property gets an implementation it gets its bits then -- the
select-side checklist is in the memory note, and the no-op file is the only
thing to replace.

Usage:  python addprops.py [--dry-run] [--only name,name,...]
The table is newprops.py next to this file.
"""

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
LIBCSS = os.path.join(HERE, '..', 'netsurf-all-3.11', 'libcss')

sys.path.insert(0, HERE)
from newprops import PROPERTIES          # noqa: E402


def path(*parts):
    return os.path.normpath(os.path.join(LIBCSS, *parts))


class Edits(object):
    """Read-modify-write with every file held until the whole run succeeds."""

    def __init__(self, dry):
        self.files = {}
        self.crlf = {}
        self.dry = dry

    def get(self, rel):
        """Read a file with its line endings normalised to \\n.

        libcss's sources are a mix of LF and CRLF in this checkout, and an
        anchor written with \\n silently fails to match a CRLF file -- which
        looks exactly like the anchor having moved. Normalise on the way in,
        remember which files were CRLF, and put them back on the way out so
        the diff stays confined to the lines actually being changed.
        """
        if rel not in self.files:
            with open(path(rel), 'r', encoding='utf-8', newline='') as f:
                text = f.read()
            self.crlf[rel] = '\r\n' in text
            self.files[rel] = text.replace('\r\n', '\n')
        return self.files[rel]

    def put(self, rel, text):
        self.files[rel] = text

    def sub(self, rel, old, new, count=1):
        text = self.get(rel)
        if old not in text:
            raise SystemExit('%s: anchor not found:\n%s' % (rel, old[:200]))
        self.put(rel, text.replace(old, new, count))

    def write(self, rel, text):
        self.files[rel] = text

    def commit(self):
        if self.dry:
            print('dry run: %d files would change' % len(self.files))
            for rel in sorted(self.files):
                print('  ' + rel)
            return
        for rel, text in self.files.items():
            if self.crlf.get(rel):
                text = text.replace('\n', '\r\n')
            with open(path(rel), 'w', encoding='utf-8', newline='') as f:
                f.write(text)
        print('wrote %d files' % len(self.files))


def append_to_table(text, decl, block):
    """Insert `block` just before the closing brace of the table at `decl`.

    Both tables this is used on are followed by other array initialisers in
    the same file, so the closing brace has to be found forwards from the
    declaration -- the last `};` in properties.c belongs to
    property_unit_mask, and appending the parse handlers there compiles as a
    unit mask and silently shifts nothing at all into place.

    The last existing row may or may not have a trailing comma (dispatch.c's
    does not), so one is added when it is missing rather than assumed.

    The row may also end in a `/* comment */`, and then the comma that decides
    the question is the one BEFORE it -- testing the last character sees the
    `/` and writes `..., /* color-adjust */,`, an empty initialiser that fails
    to compile as "cannot cast from/to void" a hundred lines away from the
    property being added. So strip a trailing comment before looking, and put
    the comma where it belongs when one is genuinely missing.
    """
    start = text.index(decl)
    end = text.index('\n};', start)
    head = text[:end]

    tail = head.rstrip()
    comment = re.search(r'(/\*.*?\*/)\s*$', tail, re.S)
    body = tail[:comment.start()].rstrip() if comment else tail

    if body and body[-1] != ',':
        body += ','
        head = (body + ' ' + comment.group(1) if comment else body) + '\n'

    return head + block + text[end + 1:]


def wrap_names(names):
    """Enum entries as tab-indented lines that fit in 79 columns."""
    out = ''
    line = '\t'

    for name in names:
        if len(line.expandtabs(8)) + len(name) + 2 > 78:
            out += line.rstrip() + '\n'
            line = '\t'
        line += name + ', '

    return out + line.rstrip() + '\n'


def enum_order(header):
    """Every entry of the propstrings enum, in declaration order.

    The enum is one `enum css_string_id { ... }` spanning three hundred lines
    with comments, `X = Y` aliases (FIRST_PROP, LAST_COLOUR) and line breaks
    anywhere. Only the entries that actually occupy a slot are wanted: an
    alias to an existing entry does not, which is what `= ` filters out.
    """
    # From the opening brace, NOT from FIRST_PROP: the enum starts with the
    # punctuation tokens, the at-rule names, the media types and the pseudo
    # classes, and every one of them owns a stringmap slot too. Starting at
    # the properties would line the two tables up 83 entries apart and the
    # mismatch would only show as a keyword resolving to the wrong string.
    start = header.index('{', header.index('\nenum {')) + 1
    end = header.index('LAST_KNOWN')
    body = re.sub(r'/\*.*?\*/', '', header[start:end], flags=re.S)

    names = []

    for item in body.split(','):
        item = item.strip()

        if not item:
            continue

        if '=' in item:
            lhs, rhs = (s.strip() for s in item.split('=', 1))
            # `ALIGN_CONTENT = FIRST_PROP` starts the run and does occupy the
            # slot; `LAST_PROP = OBJECT_POSITION` is a back-reference and
            # does not. The difference is whether the name was seen already.
            if rhs in names:
                continue
            names.append(lhs)
            continue

        if re.match(r'^[A-Z][A-Z0-9_]*$', item):
            names.append(item)

    return names


def kw_enum_name(keyword, taken):
    """A propstrings enum name for a CSS keyword.

    Some keywords collide with C or with libcss's own enum members, which is
    why the existing table has LIBCSS_DOUBLE, START_KW and friends. The same
    two escapes are applied here rather than inventing a third spelling.
    """
    name = keyword.upper().replace('-', '_')

    if name in taken:
        return None                      # already have it; reuse

    if name in ('DOUBLE', 'FLOAT', 'STATIC', 'TEXT', 'LEFT', 'RIGHT',
                'CENTER', 'INT', 'CHAR', 'AUTO_KW'):
        name = 'LIBCSS_' + name
    elif name in ('START', 'END', 'FROM', 'TO', 'IN', 'AT', 'LAST', 'SAFE',
                  'UNSAFE', 'STROKE', 'WRAP', 'FIRST', 'SELF_START',
                  'SELF_END', 'LEGACY'):
        name = name + '_KW'

    return name if name not in taken else None


def main():
    dry = '--dry-run' in sys.argv
    only = None

    for arg in sys.argv[1:]:
        if arg.startswith('--only='):
            only = set(arg.split('=', 1)[1].split(','))

    props = [p for p in PROPERTIES if only is None or p['name'] in only]

    if not props:
        raise SystemExit('nothing selected')

    e = Edits(dry)

    # ---- what is already there -----------------------------------------
    # The enum in propstrings.h and the stringmap in propstrings.c are one
    # table split across two files, related only by position -- so the
    # spelling of an existing keyword cannot be guessed from the keyword
    # (`wrap` is WRAP_STRING, `start` is START_KW, `double` is
    # LIBCSS_DOUBLE). Zip the two together and read the answer off.
    ps_h = e.get('src/parse/propstrings.h')
    enum_names = enum_order(ps_h)
    smap = re.findall(r'SMAP\("([^"]*)"\)', e.get('src/parse/propstrings.c'))

    if len(enum_names) != len(smap):
        raise SystemExit(
            'propstrings.h has %d entries but propstrings.c has %d -- the '
            'enum and the stringmap are out of step, and adding to them '
            'would misname a property that currently works' %
            (len(enum_names), len(smap)))

    taken = set(enum_names)
    by_string = {}

    for name, text in zip(enum_names, smap):
        by_string.setdefault(text, name)

    # Map each property's keywords to enum names, collecting the new ones in
    # first-use order so the enum and the stringmap stay in lockstep.
    new_kw = []                          # [(enum_name, css_keyword)]
    kwmap = {}                           # css keyword -> enum name

    for prop in props:
        for kw in prop['keywords']:
            if kw in kwmap:
                continue

            if kw in by_string:
                kwmap[kw] = by_string[kw]      # reuse, whatever it is called
                continue

            name = kw_enum_name(kw, taken)

            if name is None:
                raise SystemExit(
                    'keyword %r needs a new enum entry but every candidate '
                    'spelling is taken -- name it by hand' % kw)

            taken.add(name)
            kwmap[kw] = name
            new_kw.append((name, kw))

    # ---- 1. propstrings.h: keywords before FIRST_COLOUR ----------------
    if new_kw:
        block = ('\t/* Added by hosttools/addprops.py: keyword-only property\n'
                 '\t * values. These must stay ahead of the named-colour\n'
                 '\t * block, which has to remain contiguous. */\n'
                 + wrap_names(name for name, _ in new_kw) + '\n')
        e.sub('src/parse/propstrings.h',
              '\t/* Named colours */\n\tFIRST_COLOUR,',
              block + '\t/* Named colours */\n\tFIRST_COLOUR,')

    # ---- 2. propstrings.h: property names before LAST_PROP -------------
    last_prop = re.search(r'LAST_PROP = (\w+),', ps_h).group(1)
    e.sub('src/parse/propstrings.h',
          '\n\tLAST_PROP = %s,' % last_prop,
          '\t/* Added by hosttools/addprops.py: keyword-only properties the\n'
          '\t * parser knows and the cascade drops. */\n'
          + wrap_names(p['enum'] for p in props) +
          '\n\tLAST_PROP = %s,' % props[-1]['enum'])

    # ---- 3. propstrings.c: stringmap, same order as the enum -----------
    smap_props = ''.join('\tSMAP("%s"),\n' % p['name'] for p in props)
    smap_kw = ''.join('\tSMAP("%s"),\n' % kw for _, kw in new_kw)

    sc = e.get('src/parse/propstrings.c')
    # Properties go at the end of the FIRST_PROP..LAST_PROP run, i.e. right
    # before the entry for the first "other keyword", which is `inherit`.
    e.sub('src/parse/propstrings.c', '\tSMAP("inherit"),',
          smap_props + '\tSMAP("inherit"),')
    if new_kw:
        e.sub('src/parse/propstrings.c', '\tSMAP("aliceblue"),',
              smap_kw + '\tSMAP("aliceblue"),')

    # ---- 4. opcodes.h --------------------------------------------------
    ops = ''
    for prop in props:
        ops += '\nenum op_%s {\n' % prop['ident']
        for i, kw in enumerate(prop['keywords']):
            ops += '\t%-40s= 0x%04x%s\n' % (
                '%s_%s' % (prop['ident'].upper(),
                           kw.upper().replace('-', '_')),
                i, ',' if i + 1 < len(prop['keywords']) else '')
        ops += '};\n'
    e.sub('src/bytecode/opcodes.h', '\n#endif',
          '\n/* Added by hosttools/addprops.py. */\n' + ops + '\n#endif')

    # ---- 5. parse handler table + prototypes ---------------------------
    handlers = ('\t/* Added by hosttools/addprops.py, in propstrings order. */\n'
                + ''.join('\tcss__parse_%s,\n' % p['ident'] for p in props))
    e.put('src/parse/properties/properties.c',
          append_to_table(e.get('src/parse/properties/properties.c'),
                          'const css_prop_handler property_handlers[',
                          handlers))

    protos = ''.join(
        'css_error css__parse_%s(css_language *c,\n'
        '\t\tconst parserutils_vector *vector, int32_t *ctx,\n'
        '\t\tcss_style *result);\n' % p['ident'] for p in props)
    e.sub('src/parse/properties/properties.h', '\n#endif',
          '\n/* Added by hosttools/addprops.py. */\n' + protos + '\n#endif')

    # ---- 6. properties.gen ---------------------------------------------
    gen = ''
    for prop in props:
        kws = ' '.join('%s:0,%s_%s' % (kwmap[kw], prop['ident'].upper(),
                                       kw.upper().replace('-', '_'))
                       for kw in prop['keywords'])
        gen += ('\n%s:CSS_PROP_%s IDENT:( INHERIT: INITIAL: REVERT: UNSET: '
                '%s IDENT:)\n' % (prop['ident'], prop['ident'].upper(), kws))
    e.put('src/parse/properties/properties.gen',
          e.get('src/parse/properties/properties.gen').rstrip('\n') +
          '\n\n## Added by hosttools/addprops.py\n' + gen)

    # ---- 7. public property enum ---------------------------------------
    pub = e.get('include/libcss/properties.h')
    last = max(int(m, 16) for m in
               re.findall(r'=\s*0x([0-9a-f]+),', pub[:pub.index(
                   'CSS_N_PROPERTIES')]))
    rows = ''
    for i, prop in enumerate(props):
        rows += '\tCSS_PROP_%-32s= 0x%03x,\n' % (prop['ident'].upper(),
                                                 last + 1 + i)
    e.sub('include/libcss/properties.h', '\n\tCSS_N_PROPERTIES',
          '\n\t/* Added by hosttools/addprops.py: parsed, not computed. */\n'
          + rows + '\n\tCSS_N_PROPERTIES')

    # ---- 8. select: no-op cascade + dispatch ---------------------------
    for prop in props:
        if prop['implemented']:
            continue                     # hand-written; do not clobber
        e.write('src/select/properties/%s.c' % prop['ident'],
                NOOP_C % {'ident': prop['ident'], 'name': prop['name']})

    decls = ''.join(
        'css_error css__cascade_%(i)s(uint32_t opv, css_style *style,\n'
        '\t\tcss_select_state *state);\n'
        'css_error css__set_%(i)s_from_hint(const css_hint *hint,\n'
        '\t\tcss_computed_style *style);\n'
        'css_error css__initial_%(i)s(css_select_state *state);\n'
        'css_error css__copy_%(i)s(const css_computed_style *from,\n'
        '\t\tcss_computed_style *to);\n'
        'css_error css__compose_%(i)s(const css_computed_style *parent,\n'
        '\t\tconst css_computed_style *child,\n'
        '\t\tcss_computed_style *result);\n'
        % {'i': p['ident']} for p in props)
    e.sub('src/select/properties/properties.h', '\n#endif',
          '\n/* Added by hosttools/addprops.py: parsed, not computed. */\n'
          + decls + '\n#endif')

    mk = e.get('src/select/properties/Makefile')
    idx = mk.index('DIR_SOURCES :=')
    tail = mk.index('\n\ninclude', idx)
    e.put('src/select/properties/Makefile',
          mk[:tail] + '\t\t\t\t\\\n' +
          '\t'.join('\t%s.c\t\t\t\\\n' % p['ident'] for p in props).rstrip(
              '\t\\\n') + mk[tail:])

    disp = ('\t/* Added by hosttools/addprops.py. The inherited flag is 0 for\n'
            '\t * the parse-only ones -- with nothing stored, there is\n'
            '\t * nothing for a child to inherit. */\n'
            + ''.join('\t{\n\t\tPROPERTY_FUNCS(%s),\n\t\t%d,\n\t},\n'
                      % (p['ident'], 1 if p['inherited'] else 0)
                      for p in props))
    e.put('src/select/dispatch.c',
          append_to_table(e.get('src/select/dispatch.c'),
                          'struct prop_table prop_dispatch[', disp))

    e.commit()
    print('%d properties, %d new keywords' % (len(props), len(new_kw)))


NOOP_C = '''/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* `%(name)s` -- parsed, not computed. NOTHING RENDERS.
 *
 * What knowing the keywords buys, precisely: `@supports` and CSS.supports()
 * answer for the property truthfully, it appears in css_property_count() so
 * CSSOM has an `element.style` accessor for it, and a value assigned through
 * setProperty() is validated and reads back. What it does NOT buy is any
 * behaviour -- the cascade drops the value here, so getComputedStyle has
 * nothing to report and the layout never sees it.
 *
 * (It does not rescue neighbouring declarations either: CSS error handling
 * discards an unknown declaration on its own, never the rest of the block.)
 *
 * The value is dropped rather than given bits in css_computed_style because
 * that struct is memcmp'd on every arena lookup, and a value no layout
 * consults would cost every element on every page for nothing.
 *
 * Giving it a real implementation means the select-side checklist -- a
 * member in autogenerated_computed.h, set_/get_ in propset.h/propget.h, and
 * the four functions below written out -- and replacing this file.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_%(ident)s(uint32_t opv, css_style *style,
		css_select_state *state)
{
	UNUSED(opv);
	UNUSED(style);
	UNUSED(state);

	return CSS_OK;
}

css_error css__set_%(ident)s_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint);
	UNUSED(style);

	return CSS_OK;
}

css_error css__initial_%(ident)s(css_select_state *state)
{
	UNUSED(state);

	return CSS_OK;
}

css_error css__copy_%(ident)s(
		const css_computed_style *from,
		css_computed_style *to)
{
	UNUSED(from);
	UNUSED(to);

	return CSS_OK;
}

css_error css__compose_%(ident)s(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);
	UNUSED(child);
	UNUSED(result);

	return CSS_OK;
}
'''


if __name__ == '__main__':
    main()
