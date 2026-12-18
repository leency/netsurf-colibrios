"""Register CSS properties in libcss's order-sensitive tables from one list.

addprops.py handles keyword-only properties end to end (it also writes the
parser). This is the lower half of that job, for properties whose parser and
select side are written by hand: it edits every table that has to stay in
lockstep -- the propstrings enum + stringmap, the parse handler table and
unit-mask table, the public CSS_PROP_ enum, the dispatch table and the
select-side prototypes -- so that a hand-written parser and cascade can be
dropped in without hunting for the eleven places a property is named.

Each entry:

  name        CSS spelling ("margin-block-start")
  ident       C identifier (default: name with '-' -> '_')
  string      False if the propstrings entry already exists (an alias that is
              being re-targeted); True (default) to add one
  handler     parse handler function name, or None to leave the handler
              table alone (the alias slot is edited by hand)
  proto       True to emit a parse prototype for `handler`
  code        True (default) if the property gets a CSS_PROP_ code of its
              own; False for a pure shorthand
  unit_mask   C expression for property_unit_mask[], default 0
  select      'noop'   -> generate select/properties/<ident>.c as a no-op
              'shared' -> the five css__*_<ident> functions live in the file
                          named by `select_file`; only the prototypes and the
                          dispatch row are added
              None     -> nothing on the select side
  inherited   dispatch row's inherited flag

Usage: import and call register(entries, tag). Nothing is written when
`--dry-run` is on the command line.
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from addprops import Edits, append_to_table, wrap_names, NOOP_C  # noqa: E402


def _norm(p):
    p = dict(p)
    p.setdefault('ident', p['name'].replace('-', '_'))
    p.setdefault('enum', p['ident'].upper())
    p.setdefault('string', True)
    p.setdefault('handler', 'css__parse_' + p['ident'])
    p.setdefault('proto', True)
    p.setdefault('code', True)
    p.setdefault('unit_mask', '0')
    p.setdefault('select', 'noop')
    p.setdefault('inherited', False)
    return p


def register(entries, tag, select_file=None):
    dry = '--dry-run' in sys.argv
    props = [_norm(p) for p in entries]
    e = Edits(dry)

    new_strings = [p for p in props if p['string']]
    coded = [p for p in props if p['code']]

    # ---- propstrings.h / propstrings.c ---------------------------------
    if new_strings:
        ps_h = e.get('src/parse/propstrings.h')
        last_prop = re.search(r'LAST_PROP = (\w+),', ps_h).group(1)
        e.sub('src/parse/propstrings.h',
              '\n\tLAST_PROP = %s,' % last_prop,
              '\t/* %s */\n' % tag
              + wrap_names(p['enum'] for p in new_strings)
              + '\n\tLAST_PROP = %s,' % new_strings[-1]['enum'])
        e.sub('src/parse/propstrings.c', '\tSMAP("inherit"),',
              ''.join('\tSMAP("%s"),\n' % p['name'] for p in new_strings)
              + '\tSMAP("inherit"),')

        handlers = ('\t/* %s, in propstrings order. */\n' % tag
                    + ''.join('\t%s,\n' % p['handler']
                              for p in new_strings))
        e.put('src/parse/properties/properties.c',
              append_to_table(e.get('src/parse/properties/properties.c'),
                              'const css_prop_handler property_handlers[',
                              handlers))

    protos = ''.join(
        'css_error %s(css_language *c,\n'
        '\t\tconst parserutils_vector *vector, int32_t *ctx,\n'
        '\t\tcss_style *result);\n' % p['handler']
        for p in props if p['proto'] and p['handler'])
    if protos:
        e.sub('src/parse/properties/properties.h', '\n#endif',
              '\n/* %s */\n' % tag + protos + '\n#endif')

    # ---- unit masks + public enum --------------------------------------
    if coded:
        masks = ''.join('\t[CSS_PROP_%s] = %s,\n' % (p['enum'], p['unit_mask'])
                        for p in coded)
        text = e.get('src/parse/properties/properties.c')
        start = text.index('const uint32_t property_unit_mask[')
        end = text.index('\n};', start)
        e.put('src/parse/properties/properties.c',
              text[:end] + '\n\t/* %s */\n' % tag + masks.rstrip('\n')
              + text[end:])

        pub = e.get('include/libcss/properties.h')
        last = max(int(m, 16) for m in
                   re.findall(r'=\s*0x([0-9a-f]+),', pub[:pub.index(
                       'CSS_N_PROPERTIES')]))
        rows = ''
        for i, p in enumerate(coded):
            rows += '\tCSS_PROP_%-32s= 0x%03x,\n' % (p['enum'], last + 1 + i)
        e.sub('include/libcss/properties.h', '\n\tCSS_N_PROPERTIES',
              '\n\t/* %s */\n' % tag + rows + '\n\tCSS_N_PROPERTIES')

    # ---- select side -----------------------------------------------------
    sel = [p for p in coded if p['select'] is not None]
    if sel:
        for p in sel:
            if p['select'] == 'noop':
                e.write('src/select/properties/%s.c' % p['ident'],
                        NOOP_C % {'ident': p['ident'], 'name': p['name']})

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
            % {'i': p['ident']} for p in sel)
        e.sub('src/select/properties/properties.h', '\n#endif',
              '\n/* %s */\n' % tag + decls + '\n#endif')

        files = [p['ident'] + '.c' for p in sel if p['select'] == 'noop']
        if select_file:
            files.append(select_file)
        mk = e.get('src/select/properties/Makefile')
        for f in files:
            if f in mk:
                continue
            idx = mk.index('DIR_SOURCES :=')
            tail = mk.index('\n\ninclude', idx)
            mk = mk[:tail] + '\t\t\t\t\\\n\t\t%s' % f + mk[tail:]
        e.put('src/select/properties/Makefile', mk)

        disp = ('\t/* %s */\n' % tag
                + ''.join('\t{\n\t\tPROPERTY_FUNCS(%s),\n\t\t%d,\n\t},\n'
                          % (p['ident'], 1 if p['inherited'] else 0)
                          for p in sel))
        e.put('src/select/dispatch.c',
              append_to_table(e.get('src/select/dispatch.c'),
                              'struct prop_table prop_dispatch[', disp))

    e.commit()
    print('%s: %d properties (%d new names, %d coded)'
          % (tag, len(props), len(new_strings), len(coded)))
