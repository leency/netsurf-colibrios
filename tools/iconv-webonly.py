#!/usr/bin/env python3
"""
Trim GNU libiconv 1.14 to the encodings a web browser can ever be asked for.

libiconv is the decoder for every document NetSurf loads: libparserutils is
built WITH its iconv filter (-DWITHOUT_ICONV_FILTER is commented out in its
Makefile.config), so a page in Shift_JIS or windows-1251 goes through here.
That is why this removes only what no browser decodes at all, and leaves
everything that is even arguably reachable:

  dropped   encodings that are not in the WHATWG Encoding Standard and that no
            WHATWG label maps onto -- Chrome and Firefox treat them as unknown,
            so no working site can depend on them.

  kept      everything else, including names WHATWG lists under another
            encoding (TIS-620 and ISO-8859-11 -> windows-874, KOI8-RU ->
            KOI8-U, x-mac-ukrainian -> x-mac-cyrillic), the ISO-2022-CN/-KR
            and HZ group WHATWG maps to "replacement" (NetSurf decodes those
            today; a decision taken on 2026-09-11 to keep them), the raw
            JIS/GB/KSC sets parserutils can name, and the whole UTF/UCS family.

A document that still declares a dropped encoding does not fail: iconv_open
returns EINVAL, parserutils reports PARSERUTILS_BADENCODING, and both hubbub
(parser.c) and html.c fall back to Windows-1252.

What changes, and why it is done here rather than with gperf:

  encodings.def  the DEFENCODING blocks are removed, so the converters and
                 their tables are no longer referenced and the compiler drops
                 them (they are all static).
  aliases.h      gperf's perfect-hash table names encodings as ei_<ident>.
                 A removed encoding's slots become {-1} -- exactly how gperf
                 itself marks an empty slot -- so aliases_lookup() misses on
                 those names and on nothing else. The hash, the key lengths
                 and every other slot are untouched.
  canonical.h    one line per encodings.def entry, in the same order, indexed
                 by encoding number. The same entries are removed so the
                 table stays aligned with the renumbered enum.
  iconv.c        copied verbatim, so its quoted #includes find the trimmed
                 files above before the pristine ones beside the original.

The upstream tree is not modified.

Usage: iconv-webonly.py <libiconv-1.14/lib> <output dir>
"""
import os
import re
import shutil
import sys

# Primary DEFENCODING names, as spelled in lib/encodings.def.
DROP = [
    # Unicode forms no browser decodes (UTF-7 is refused outright by WHATWG)
    "UTF-7", "C99", "JAVA",
    # DOS code pages outside WHATWG (IBM866 stays)
    "CP850", "CP862", "CP1131",
    # Mac code pages outside WHATWG (MacRoman, MacCyrillic, MacUkraine stay)
    "MacCentralEurope", "MacIceland", "MacCroatian", "MacRomania",
    "MacGreek", "MacTurkish", "MacHebrew", "MacArabic", "MacThai",
    # Other single-byte sets no browser knows
    "HP-ROMAN8", "NEXTSTEP", "ARMSCII-8", "GEORGIAN-ACADEMY", "GEORGIAN-PS",
    "KOI8-T", "PT154", "RK1048", "MULELAO-1", "CP1133", "VISCII", "TCVN",
    # CJK outside WHATWG. ISO-IR-165's tables stay: ISO-2022-CN-EXT uses them.
    "ISO-IR-165", "ISO-2022-JP-1", "ISO-2022-JP-2", "EUC-TW", "JOHAB",
]

STRPOOL = r'\(int\)\(long\)&\(\(struct stringpool_t \*\)0\)->stringpool_str\d+'


def die(msg):
    sys.stderr.write("iconv-webonly.py: %s\n" % msg)
    sys.exit(1)


def read(path):
    with open(path, encoding="latin-1", newline="") as f:
        return f.read()


def write(path, text):
    with open(path, "w", encoding="latin-1", newline="") as f:
        f.write(text)


def main():
    if len(sys.argv) != 3:
        die("usage: iconv-webonly.py <libiconv-1.14/lib> <output dir>")
    src, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)

    # --- encodings.def: find every DEFENCODING block ---------------------
    lines = read(os.path.join(src, "encodings.def")).split("\n")
    blocks = []                    # (first line, last line, name, ident)
    i = 0
    while i < len(lines):
        m = re.match(r'^DEFENCODING\(\( "([^"]+)"', lines[i])
        if not m:
            i += 1
            continue
        j = i
        while not lines[j].rstrip().endswith("})"):
            j += 1
            if j >= len(lines):
                die("unterminated DEFENCODING for %s" % m.group(1))
        ident = None
        for k in range(i + 1, j + 1):
            mm = re.match(r'^\s+([a-z0-9_]+),\s*$', lines[k])
            if mm:
                ident = mm.group(1)
                break
        if ident is None:
            die("no identifier in DEFENCODING for %s" % m.group(1))
        blocks.append((i, j, m.group(1), ident))
        i = j + 1

    names = [b[2] for b in blocks]
    missing = [n for n in DROP if n not in names]
    if missing:
        die("not in encodings.def: %s" % ", ".join(missing))

    drop_idx = {k for k, b in enumerate(blocks) if b[2] in DROP}
    drop_ident = {blocks[k][3] for k in drop_idx}

    kill = set()
    for k in drop_idx:
        first, last = blocks[k][0], blocks[k][1]
        kill.update(range(first, last + 1))
        # and the blank separator after the block, to keep the file tidy
        if last + 1 < len(lines) and lines[last + 1].strip() == "":
            kill.add(last + 1)
    write(os.path.join(out, "encodings.def"),
          "\n".join(l for n, l in enumerate(lines) if n not in kill))

    # --- aliases.h: blank the slots that name a dropped encoding ---------
    aliases = read(os.path.join(src, "aliases.h"))
    if "if (o >= 0)" not in aliases:
        # Without the empty-slot test a {-1} slot would be dereferenced.
        die("aliases_lookup() has no empty-slot check; this aliases.h is "
            "not the gperf output this script was written against")
    total = 0
    for ident in sorted(drop_ident):
        pat = re.compile(r'\{' + STRPOOL + r', ei_' + ident + r'\}')
        aliases, n = pat.subn("{-1}", aliases)
        if n == 0:
            die("no alias slots for ei_%s" % ident)
        total += n
    for ident in drop_ident:
        if re.search(r'\bei_' + ident + r'\b', aliases):
            die("ei_%s still referenced in aliases.h" % ident)
    write(os.path.join(out, "aliases.h"), aliases)

    # --- canonical.h: one line per block, same order ----------------------
    canon = read(os.path.join(src, "canonical.h")).split("\n")
    entries = [n for n, l in enumerate(canon) if "stringpool_str" in l]
    if len(entries) != len(blocks):
        die("canonical.h has %d entries for %d encodings"
            % (len(entries), len(blocks)))
    gone = {entries[k] for k in drop_idx}
    write(os.path.join(out, "canonical.h"),
          "\n".join(l for n, l in enumerate(canon) if n not in gone))

    shutil.copyfile(os.path.join(src, "iconv.c"), os.path.join(out, "iconv.c"))

    print("iconv-webonly: %d of %d encodings dropped, %d alias slots blanked"
          % (len(drop_idx), len(blocks), total))


if __name__ == "__main__":
    main()
