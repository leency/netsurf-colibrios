#!/usr/bin/env python3
"""hunkfilter.py <file> <out.patch> <keep-regex> [--invert]

Take `git diff -- <file>` (working tree vs index), keep only the hunks whose
+/- lines match the regex, renumber the new-side line starts so the patch
applies with `git apply --cached`, and write it to out.patch.
"""
import re
import subprocess
import sys

path, out, rx = sys.argv[1], sys.argv[2], sys.argv[3]
invert = '--invert' in sys.argv[4:]
pat = re.compile(rx)

diff = subprocess.run(['git', 'diff', '-U3', '--', path],
                      capture_output=True, text=True, encoding='utf-8',
                      errors='surrogateescape').stdout
lines = diff.splitlines(keepends=True)

header = []
hunks = []
cur = None
for ln in lines:
    if ln.startswith('@@'):
        cur = [ln]
        hunks.append(cur)
    elif cur is None:
        header.append(ln)
    else:
        cur.append(ln)

hre = re.compile(r'^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@(.*)$')

kept = []
delta = 0  # new-side shift caused by dropped hunks
for h in hunks:
    m = hre.match(h[0].rstrip('\n'))
    ostart, ocount, nstart, ncount, tail = m.groups()
    ocount = int(ocount) if ocount is not None else 1
    ncount = int(ncount) if ncount is not None else 1
    body = h[1:]
    changed = [b for b in body if b[:1] in '+-']
    match = any(pat.search(b[1:]) for b in changed)
    if invert:
        match = not match
    if match:
        newstart = int(nstart) - delta
        h[0] = '@@ -%s,%d +%d,%d @@%s\n' % (ostart, ocount, newstart,
                                            ncount, tail)
        kept.extend(h)
    else:
        delta += ncount - ocount

with open(out, 'w', encoding='utf-8', errors='surrogateescape',
          newline='\n') as f:
    if kept:
        f.writelines(header)
        f.writelines(kept)

print('%s: kept %d of %d hunks' % (path, sum(1 for h in hunks
      if h[0] in kept), len(hunks)))
