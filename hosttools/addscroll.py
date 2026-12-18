"""CSS Scroll Snap 1 -- register scroll-margin-* and scroll-padding-*.

Order matters twice over. The eight flow-relative longhands come FIRST so
that they sit directly after the CSS Logical 1 corner radii and keep the
logical table in select/properties/logical.c contiguous (it is indexed by
opcode less CSS_PROP_MARGIN_BLOCK_START). The eight physical longhands
follow; their storage is the on-demand `rare` block of the computed style
(select/properties/scroll.c). The six shorthands have no code.

Run once, after addlogical.py: python hosttools/addscroll.py [--dry-run]
"""
from regprops import register

SIDES = ['block-start', 'block-end', 'inline-start', 'inline-end']
PHYS = ['top', 'right', 'bottom', 'left']

logical = []
for s in SIDES:
    logical.append(dict(name='scroll-margin-' + s, select='shared',
                        unit_mask='UNIT_MASK_SCROLL_MARGIN'))
for s in SIDES:
    logical.append(dict(name='scroll-padding-' + s, select='shared',
                        unit_mask='UNIT_MASK_SCROLL_PADDING'))

physical = []
for s in PHYS:
    physical.append(dict(name='scroll-margin-' + s, select='shared',
                         unit_mask='UNIT_MASK_SCROLL_MARGIN'))
for s in PHYS:
    physical.append(dict(name='scroll-padding-' + s, select='shared',
                         unit_mask='UNIT_MASK_SCROLL_PADDING'))

shorthands = [dict(name=n, code=False, select=None) for n in [
    'scroll-margin', 'scroll-margin-block', 'scroll-margin-inline',
    'scroll-padding', 'scroll-padding-block', 'scroll-padding-inline',
]]

register(logical, 'CSS Scroll Snap 1, flow-relative (addscroll.py)',
         select_file='logical.c')
register(physical + shorthands, 'CSS Scroll Snap 1 (addscroll.py)',
         select_file='scroll.c')
