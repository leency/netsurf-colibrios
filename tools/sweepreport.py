"""Turn what sweepsrv.py collected into one verdict per fixture.

The collector walks the DOM and emits one line per text node, so a badge that
reads "11 pass . 0 fail" on screen arrives as four separate lines. Everything
here therefore works on the text flattened back to one line.

Failure is: a non-zero `N fail` tally, or the word FAIL in capitals, which is
how the fixtures that print per-check verdicts spell a bad one. Lowercase
"fail" inside a sentence does not count -- most of these pages explain in
their own prose what a failure would look like, and counting that made
fgindex.html and stackfix.html look broken when they were only describing
themselves.

    python sweepreport.py <collect-dir> [tests-dir] [--verbose]
"""
import os
import re
import sys

args = [a for a in sys.argv[1:] if not a.startswith("--")]
OUT = args[0]
TESTS = args[1] if len(args) > 1 else None
VERBOSE = "--verbose" in sys.argv

# `(?!\s*=)`: dpuanswer.html logs `total 15/15 fail=0`, and without it the
# "15" in front read as fifteen failures. The count after `fail=` is the tally.
TALLY = re.compile(r"(\d+)\s*(?:·|\.|,|-)?\s*fail(?:ure)?s?\b(?!\s*=)", re.I)
EQTALLY = re.compile(r"\bfail(?:ure)?s?\s*=\s*(\d+)", re.I)
PASSTALLY = re.compile(r"(\d+)\s*(?:·|\.|,|-)?\s*pass(?:ed)?\b", re.I)
CAPS = re.compile(r"(?<![A-Za-z])FAIL(?![A-Za-z])")
GOOD = re.compile(r"\bpass(ed)?\b|\bok\b|\bdone\b", re.I)
MARKER = re.compile(
    r'<meta\s+name=["\']ns-sweep["\']\s+content=["\']([^"\']+)["\']', re.I)


def marker(name):
    """The fixture's own ns-sweep hint, so a page that cannot be graded
    unattended is reported as such instead of as a silent failure."""
    if not TESTS:
        return None
    try:
        with open(os.path.join(TESTS, name + ".html"), "rb") as f:
            head = f.read(4096).decode("utf-8", "replace")
    except OSError:
        return None
    m = MARKER.search(head)
    return m.group(1).strip().lower() if m else None


bad, none, ok, marked = [], [], [], []
for f in sorted(os.listdir(OUT)):
    if not f.endswith(".txt"):
        continue
    name = f[:-4]
    text = open(os.path.join(OUT, f), encoding="utf-8", errors="replace").read()
    if "SWEEP-SKIPPED" in text:
        none.append((name, "browser died on it twice"))
        continue

    flat = " ".join(text.split())
    tallies = [int(n) for n in TALLY.findall(flat) + EQTALLY.findall(flat)]
    caps = len(CAPS.findall(flat))
    why = []
    if any(n > 0 for n in tallies):
        why.append("tally %s fail" % "/".join(str(n) for n in tallies if n > 0))
    if caps:
        why.append("%d x FAIL" % caps)

    if why:
        m = CAPS.search(flat)
        ctx = flat[max(0, m.start() - 60):m.start() + 90] if m else ""
        bad.append((name, ", ".join(why), ctx))
    elif tallies or PASSTALLY.search(flat) or GOOD.search(flat):
        ok.append(name)
    else:
        hint = marker(name)
        if hint:
            marked.append((name, hint))
        else:
            none.append((name, flat[:70]))

print("collected %d: %d clean, %d failing, %d not gradeable by design, "
      "%d without a verdict"
      % (len(bad) + len(none) + len(ok) + len(marked), len(ok), len(bad),
         len(marked), len(none)))
print()
if bad:
    print("== failing ==")
    for name, why, ctx in bad:
        print("  %-24s %s" % (name, why))
        if ctx:
            print("        ...%s..." % ctx)
    print()
if none:
    print("== no verdict, and no marker saying why ==")
    for name, first in none:
        print("  %-24s %s" % (name, first))
    print()
if marked:
    print("== not gradeable unattended (the fixture says so itself) ==")
    for name, hint in marked:
        print("  %-24s %s" % (name, hint))
if VERBOSE:
    print()
    print("== clean ==")
    print("  " + " ".join(ok))
