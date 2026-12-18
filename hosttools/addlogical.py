"""CSS Logical Properties 1 -- register the flow-relative box properties.

The 34 longhands get CSS_PROP_ codes of their own, in the order the table in
src/select/properties/logical.c indexes them by (it is arithmetic on
CSS_PROP_MARGIN_BLOCK_START, so the order here is load-bearing). The 18
shorthands are parse-time expansions into those longhands and have no code.

Fourteen of the names were already in propstrings as aliases parsed
straight into their physical property; their handler-table slots are
re-pointed by hand (they sit in the middle of the table, not at its end).

Run once: python hosttools/addlogical.py [--dry-run]
"""
from regprops import register

SIDES = ['block-start', 'block-end', 'inline-start', 'inline-end']

longhands = []

for s in SIDES:
    longhands.append(dict(name='margin-' + s,
                          string=s.startswith('block'),
                          unit_mask='UNIT_MASK_MARGIN_SIDE'))
for s in SIDES:
    longhands.append(dict(name='padding-' + s,
                          string=s.startswith('block'),
                          unit_mask='UNIT_MASK_PADDING_SIDE'))
for s in SIDES:
    longhands.append(dict(name='inset-' + s, string=False,
                          unit_mask='UNIT_MASK_TOP'))
for n, m in [('block-size', 'UNIT_MASK_HEIGHT'),
             ('inline-size', 'UNIT_MASK_WIDTH'),
             ('min-block-size', 'UNIT_MASK_MIN_HEIGHT'),
             ('min-inline-size', 'UNIT_MASK_MIN_WIDTH'),
             ('max-block-size', 'UNIT_MASK_MAX_HEIGHT'),
             ('max-inline-size', 'UNIT_MASK_MAX_WIDTH')]:
    longhands.append(dict(name=n, string=False, unit_mask=m))
for part, mask in [('width', 'UNIT_MASK_BORDER_SIDE_WIDTH'),
                   ('style', 'UNIT_MASK_BORDER_SIDE_STYLE'),
                   ('color', 'UNIT_MASK_BORDER_SIDE_COLOR')]:
    for s in SIDES:
        longhands.append(dict(name='border-%s-%s' % (s, part),
                              unit_mask=mask))
for c in ['start-start', 'start-end', 'end-start', 'end-end']:
    longhands.append(dict(name='border-%s-radius' % c,
                          unit_mask='UNIT_MASK_BORDER_TOP_LEFT_RADIUS'))

for p in longhands:
    p['select'] = 'shared'

shorthands = [dict(name=n, code=False, select=None) for n in [
    'margin-block', 'margin-inline', 'padding-block', 'padding-inline',
    'inset-block', 'inset-inline',
    'border-block', 'border-inline',
    'border-block-start', 'border-block-end',
    'border-inline-start', 'border-inline-end',
    'border-block-width', 'border-block-style', 'border-block-color',
    'border-inline-width', 'border-inline-style', 'border-inline-color',
]]

register(longhands + shorthands, 'CSS Logical Properties 1 (addlogical.py)',
         select_file='logical.c')
