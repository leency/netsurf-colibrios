#!/usr/bin/env python3
"""Turn two tools/sweep.py collections into one verdict table.

    python tools/sweep-report.py <ns-dir> <chrome-dir> [--fails]

A fixture is PASS when its collected text carries no FAIL token.  Chrome is
there to separate a port bug from a fixture whose expectation is simply wrong:
counters.html asserts a 901px column that Chrome renders at 81px, so a FAIL in
both is the fixture's problem, not NetSurf's.

Not every fixture shouts in capitals -- collections.html reports "27 pass . 0
fail", manystyles.html "all 300 sheets applied -- pass" -- so a text with no
PASS/FAIL badge at all falls back to whatever tally it keeps itself.  A row
that still comes out "none" needs reading by hand: hittest.html wants real
mouse clicks and ebayhdr.html is a visual repro that asserts nothing.
"""
import os
import re
import sys

FAIL_RX = re.compile(r'\bFAIL\b')
PASS_RX = re.compile(r'\bPASS\b')
# Fixtures that keep their own tally ("27 pass . 0 fail", "3 failed").
SUM_FAIL_RX = re.compile(r'(\d+)\s+fail(?:ed|ures?|s)?\b', re.I)
SUM_PASS_RX = re.compile(r'(\d+)\s+pass(?:ed|es)?\b', re.I)


def load(d):
    out = {}
    if not os.path.isdir(d):
        return out
    for f in sorted(os.listdir(d)):
        if not f.endswith('.txt'):
            continue
        with open(os.path.join(d, f), encoding='utf-8', errors='replace') as fh:
            out[f[:-4]] = fh.read()
    return out


def verdict(text):
    if text is None:
        return '-', 0, 0
    nf = len(FAIL_RX.findall(text))
    np = len(PASS_RX.findall(text))
    if not nf and not np:
        # No uppercase badges: fall back to the fixture's own tally line.
        nf = sum(int(m) for m in SUM_FAIL_RX.findall(text))
        np = sum(int(m) for m in SUM_PASS_RX.findall(text))
    if nf:
        return 'FAIL', np, nf
    if np:
        return 'PASS', np, nf
    return 'none', np, nf


def contexts(text, width=150):
    out = []
    rx = FAIL_RX if FAIL_RX.search(text or '') else SUM_FAIL_RX
    for m in rx.finditer(text or ''):
        s = max(0, m.start() - 20)
        out.append(re.sub(r'\s+', ' ', text[s:m.start() + width]).strip())
    return out


def main():
    ns_dir, ch_dir = sys.argv[1], sys.argv[2]
    show_fails = '--fails' in sys.argv
    ns, ch = load(ns_dir), load(ch_dir)
    names = sorted(set(ns) | set(ch))

    rows = []
    for n in names:
        nv, npass, nfail = verdict(ns.get(n))
        cv, cpass, cfail = verdict(ch.get(n))
        rows.append((n, nv, npass, nfail, cv, cpass, cfail))

    print('%-26s %-6s %5s %5s   %-6s %5s %5s' %
          ('fixture', 'NS', 'pass', 'fail', 'Chrome', 'pass', 'fail'))
    print('-' * 74)
    for n, nv, np_, nf, cv, cp, cf in rows:
        mark = ''
        if nv == 'FAIL' and cv == 'FAIL':
            mark = '  <- both'
        elif nv == 'FAIL':
            mark = '  <- NetSurf only'
        elif nv in ('none', '-'):
            mark = '  <- no verdict'
        print('%-26s %-6s %5d %5d   %-6s %5d %5d%s' % (n, nv, np_, nf, cv, cp, cf, mark))

    npass = sum(1 for r in rows if r[1] == 'PASS')
    nfail = sum(1 for r in rows if r[1] == 'FAIL')
    nboth = sum(1 for r in rows if r[1] == 'FAIL' and r[4] == 'FAIL')
    nnone = len(rows) - npass - nfail
    print('-' * 74)
    print('NetSurf: %d PASS, %d FAIL (%d of them also FAIL in Chrome), %d without a verdict'
          % (npass, nfail, nboth, nnone))

    if show_fails:
        for n, nv, np_, nf, cv, cp, cf in rows:
            if nv != 'FAIL':
                continue
            print('\n=== %s  (NetSurf %d fail / Chrome %s %d fail)' % (n, nf, cv, cf))
            for c in contexts(ns.get(n))[:12]:
                print('   NS  ' + c)
            if cv == 'FAIL':
                for c in contexts(ch.get(n))[:12]:
                    print('   CH  ' + c)


if __name__ == '__main__':
    main()
