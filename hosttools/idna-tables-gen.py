#!/usr/bin/env python3
"""Emit an IANA-format IDNA2008 derived-properties CSV for a modern Unicode.

Why this exists
---------------
NetSurf builds utils/idna_props.h with tools/idna-derived-props-gen.pl, which
eats two files: IANA's idna-tables-properties.csv and the UCD's
DerivedJoiningType.txt.  The joining types are published for every Unicode
release, but IANA stopped publishing the derived-properties registry after
Unicode 12.0.0 (2019), so the perl script alone cannot be taken past that
point.

RFC 5892 defines the properties as a pure function of the UCD, and the Python
`idna` package -- the reference IDNA2008 implementation -- ships that function's
output for the Unicode version it targets.  This script reads it back out and
prints it in IANA's CSV shape, so the existing perl generator keeps working
unchanged.

The derivation here mirrors RFC 5892 section 2.7: a code point is UNASSIGNED
when its General_Category is Cn *and* it is not a noncharacter; noncharacters
therefore land in DISALLOWED, which is what IANA's own tables do.

Usage:
    python idna-tables-gen.py DerivedGeneralCategory.txt > idna-tables-properties.csv
    python idna-tables-gen.py --check DerivedGeneralCategory.txt iana-12.0.0.csv
    python idna-tables-gen.py --dump DerivedGeneralCategory.txt DerivedJoiningType.txt

The --check form diffs the generated table against a published IANA registry.
Disagreements are only legitimate where the older Unicode had nothing assigned,
so anything else it prints is a bug in this script and must be looked at.

The --dump form writes one "codepoint property joining-type" line per code
point, to diff against idnatest.exe -- that closes the loop on the perl
generator and on the C lookup in utils/idna.c.
"""

import sys

import idna.idnadata

MAX_CP = 0x10FFFF


def unpack(ranges):
    """idna packs a range as (start << 32) | end, with end exclusive."""
    for value in ranges:
        yield value >> 32, (value & 0xFFFFFFFF) - 1


def read_general_category(path):
    """Return the set of code points whose General_Category is Cn."""
    unassigned = set()
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            cps, _, category = (part.strip() for part in line.partition(";"))
            if category != "Cn":
                continue
            if ".." in cps:
                first, last = cps.split("..")
            else:
                first = last = cps
            unassigned.update(range(int(first, 16), int(last, 16) + 1))
    return unassigned


def is_noncharacter(cp):
    return 0xFDD0 <= cp <= 0xFDEF or (cp & 0xFFFE) == 0xFFFE


def build_table(gc_path):
    props = ["DISALLOWED"] * (MAX_CP + 1)

    for cp in read_general_category(gc_path):
        if not is_noncharacter(cp):
            props[cp] = "UNASSIGNED"

    for name in ("PVALID", "CONTEXTJ", "CONTEXTO"):
        for first, last in unpack(idna.idnadata.codepoint_classes[name]):
            for cp in range(first, last + 1):
                props[cp] = name

    return props


def to_ranges(props):
    start = 0
    for cp in range(1, MAX_CP + 2):
        if cp > MAX_CP or props[cp] != props[start]:
            yield start, cp - 1, props[start]
            start = cp


def read_iana(path):
    """Read a published registry back into a per-code-point list."""
    props = ["DISALLOWED"] * (MAX_CP + 1)
    with open(path, encoding="utf-8") as f:
        next(f)  # header
        for line in f:
            fields = line.strip().split(",")
            if len(fields) < 2:
                continue
            cps, prop = fields[0], fields[1]
            if "-" in cps:
                first, last = cps.split("-")
            else:
                first = last = cps
            for cp in range(int(first, 16), int(last, 16) + 1):
                props[cp] = prop
    return props


def check(gc_path, iana_path):
    ours = build_table(gc_path)
    theirs = read_iana(iana_path)
    expected = unexpected = 0

    for cp in range(MAX_CP + 1):
        if ours[cp] == theirs[cp]:
            continue
        if theirs[cp] == "UNASSIGNED":
            # Assigned since that Unicode version -- the whole point.
            expected += 1
            continue
        unexpected += 1
        if unexpected <= 20:
            print("U+%04X: %s here, %s in %s" %
                  (cp, ours[cp], theirs[cp], iana_path), file=sys.stderr)

    print("newly assigned since that registry: %d code points" % expected,
          file=sys.stderr)
    print("disagreements on already-assigned code points: %d" % unexpected,
          file=sys.stderr)
    return 1 if unexpected else 0


def read_joining_types(path):
    """Return a per-code-point list of Joining_Type, defaulting to U."""
    types = ["U"] * (MAX_CP + 1)
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            cps, _, jt = (part.strip() for part in line.partition(";"))
            if ".." in cps:
                first, last = cps.split("..")
            else:
                first = last = cps
            for cp in range(int(first, 16), int(last, 16) + 1):
                types[cp] = jt[0]
    return types


def dump(gc_path, jt_path):
    props = build_table(gc_path)
    types = read_joining_types(jt_path)
    out = sys.stdout
    for cp in range(MAX_CP + 1):
        out.write("%04X %s %s\n" % (cp, props[cp], types[cp]))
    return 0


def main(argv):
    if len(argv) == 4 and argv[1] == "--check":
        return check(argv[2], argv[3])
    if len(argv) == 4 and argv[1] == "--dump":
        return dump(argv[2], argv[3])
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2

    print("# Generated from the Python idna package, Unicode %s"
          % idna.idnadata.__version__, file=sys.stderr)
    out = sys.stdout
    out.write("Codepoint,Property,Status,Description\n")
    for first, last, prop in to_ranges(build_table(argv[1])):
        cps = "%04X" % first if first == last else "%04X-%04X" % (first, last)
        out.write("%s,%s,,\n" % (cps, prop))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
