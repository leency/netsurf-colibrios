#!/usr/bin/env python3
"""Turn a guest BOXDUMP.TXT (F8) into the element tree hasperf.exe -T reads.

The box tree is not the element tree: anonymous boxes (INLINE_CONTAINER, the
BLOCKs a flex or table container synthesises) carry no tag and must collapse
into their nearest tagged ancestor. Indentation is two spaces per box level,
and a tagged box prints `<TAG>` followed by `cls[...]` when it has classes.

Output, one element per line:

    <element-depth>\t<TAG>\t<class class ...>

Elements laid out in several boxes (an inline split over lines) appear once
per box, so the count runs a little above the document's; that inflates
sibling counts slightly and nothing else.

    python tools/boxdump_tree.py BOXDUMP.TXT > ab-tree.txt
"""
import re
import sys

HEAD = re.compile(r'^(\s*)0x[0-9a-f]+ ')
TAG = re.compile(r'<([A-Za-z][-A-Za-z0-9]*)>')
CLS = re.compile(r'cls\[([^\]]*)\]')


def main(path, out):
    # cur[d] is the element a box at depth d hangs under; 0 is "no element".
    cur = [0] * 4096
    depth_of = {0: -1}
    n = 0

    for line in open(path, encoding='utf-8', errors='replace'):
        m = HEAD.match(line)
        if m is None:
            continue
        d = len(m.group(1)) // 2
        if d + 1 >= len(cur):
            continue

        # Everything past the first `{` is the computed style, which quotes
        # property values and must not be scanned for a tag.
        head = line.split(' {', 1)[0]
        t = TAG.search(head, m.end())

        if t is None:
            # Anonymous box: children still belong to the tagged ancestor.
            cur[d + 1] = cur[d]
            continue

        c = CLS.search(head, t.end())
        n += 1
        parent = cur[d]
        depth_of[n] = depth_of[parent] + 1
        cur[d + 1] = n
        out.write("%d\t%s\t%s\n" % (depth_of[n], t.group(1).upper(),
                                    c.group(1) if c else ""))

    print("%d elements" % n, file=sys.stderr)


if __name__ == '__main__':
    main(sys.argv[1], sys.stdout)
