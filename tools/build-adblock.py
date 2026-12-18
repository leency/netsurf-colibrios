#!/usr/bin/env python3
"""Build res/adblock.dat -- the domain blocklist the ColibriOS port loads.

Takes the usual open lists (hosts files, or the ``||domain^`` subset of
EasyList/AdGuard syntax), keeps only what a domain-level blocker can act on,
and writes a hash table the browser can mmap-in-one-read and probe without
allocating or comparing strings.  See kolibri_adblock.c for the consuming
side; the hash here and the hash there must stay identical.

Usage:
    python tools/build-adblock.py FILE_OR_URL [FILE_OR_URL ...]
    python tools/build-adblock.py --default          # a sane list set
    python tools/build-adblock.py --print-sources    # show them, fetch nothing

URLs are only fetched when given explicitly (or with --default); local paths
never touch the network.
"""

import argparse
import struct
import sys
import urllib.request
from pathlib import Path

# Widely used, permissively licensed, domain-only (or domain-mostly) lists.
# Deliberately conservative: these break far less than the full EasyList,
# and the cosmetic rules we cannot run are dropped anyway.
DEFAULT_SOURCES = [
    # AdGuard's DNS filter -- adblock syntax, ||domain^ rules.
    "https://adguardteam.github.io/AdGuardSDNSFilter/Filters/filter.txt",
    # Peter Lowe's ad/tracking server list, hosts format.
    "https://pgl.yoyo.org/adservers/serverlist.php?hostformat=hosts&showintro=0&mimetype=plaintext",
]

FNV64_OFFSET = 0x_CBF2_9CE4_8422_2325
FNV64_PRIME = 0x_0000_0100_0000_01B3
MASK64 = (1 << 64) - 1

MAGIC = b"NSKADBL1"
MAX_LOAD = 0.7

# Hosts files point blocked names at one of these; anything else is a real
# mapping the user may have put there on purpose.
NULL_IPS = {"0.0.0.0", "127.0.0.1", "::", "::1", "0000:0000:0000:0000:0000:0000:0000:0000"}

# Never block these however a list spells them: some appear in aggressive
# lists and taking them out breaks ordinary browsing rather than ads.
NEVER = {"localhost", "localhost.localdomain", "broadcasthost", "local"}


def domain_hash(domain: str) -> int:
    """FNV-1a 64 over the lowercased domain read BACKWARDS.

    Backwards so that the browser, scanning a host from the right, has the
    hash of every parent domain ready at each label boundary in a single
    pass.  0 marks an empty slot, so it is remapped.
    """
    h = FNV64_OFFSET
    for byte in reversed(domain.encode("ascii")):
        h = ((h ^ byte) * FNV64_PRIME) & MASK64
    return h or 1


def valid_domain(d: str) -> bool:
    if not d or len(d) > 253 or "." not in d or d in NEVER:
        return False
    for label in d.split("."):
        if not label or len(label) > 63:
            return False
        for ch in label:
            if not (ch.isascii() and (ch.isalnum() or ch in "-_")):
                return False
    # A bare IP is not something suffix matching can help with, and the
    # browser only ever looks up names.
    return not d.replace(".", "").isdigit()


def parse(text: str):
    """Yield (domain, is_exception) from any of the supported list formats."""
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] in "!#[":
            continue

        # Adblock syntax.
        if line.startswith("||") or line.startswith("@@||"):
            exception = line.startswith("@@")
            body = line[4:] if exception else line[2:]
            opts = ""
            if "$" in body:
                body, opts = body.split("$", 1)
            # A domain-only rule ends at ^, / or end of string. Anything that
            # keeps going is a path/regex rule we cannot evaluate here.
            if body.endswith("^"):
                body = body[:-1]
            if any(c in body for c in "^/*|"):
                continue
            # Option-carrying rules are fine as long as the options do not
            # narrow the rule to something a domain blocker would get wrong
            # (e.g. $domain= makes it conditional on the *document*).
            if opts and any(o.split("=")[0].lstrip("~") in
                            ("domain", "csp", "replace", "removeparam")
                            for o in opts.split(",")):
                continue
            d = body.lower().rstrip(".")
            if valid_domain(d):
                yield d, exception
            continue

        # Cosmetic / scriptlet rules: nothing to do at the network layer.
        if "##" in line or "#@#" in line or "#%#" in line:
            continue

        # Hosts format, or a plain one-domain-per-line list.
        parts = line.split("#", 1)[0].split()
        if not parts:
            continue
        if len(parts) >= 2 and parts[0] in NULL_IPS:
            names = parts[1:]
        elif len(parts) == 1:
            names = parts
        else:
            continue
        for name in names:
            d = name.lower().rstrip(".")
            if valid_domain(d):
                yield d, False


def load(source: str) -> str:
    p = Path(source)
    if p.exists():
        return p.read_text(encoding="utf-8", errors="replace")
    if source.startswith(("http://", "https://")):
        print(f"  fetching {source}", file=sys.stderr)
        req = urllib.request.Request(
            source, headers={"User-Agent": "netsurf-kolibrios-adblock-build"})
        with urllib.request.urlopen(req, timeout=60) as r:
            return r.read().decode("utf-8", errors="replace")
    raise SystemExit(f"not a file and not an http(s) URL: {source}")


def prune_redundant(domains: set) -> set:
    """Drop entries a parent already covers.

    The browser matches on suffix, so ads.example.com is pointless once
    example.com is listed -- and dropping it shrinks the table, which is the
    only thing that costs memory here.
    """
    kept = set()
    for d in domains:
        parts = d.split(".")
        if not any(".".join(parts[i:]) in domains
                   for i in range(1, len(parts) - 1)):
            kept.add(d)
    return kept


def build_table(domains: set):
    slots = 1
    while slots * MAX_LOAD < len(domains) + 1:
        slots <<= 1

    table = [0] * slots
    mask = slots - 1
    collisions = 0
    for d in domains:
        h = domain_hash(d)
        i = h & mask
        while table[i] != 0:
            if table[i] == h:
                break           # same domain twice, or a 64-bit collision
            i = (i + 1) & mask
            collisions += 1
        table[i] = h

    header = MAGIC + struct.pack("<II", slots, len(domains))
    return header + struct.pack(f"<{slots}Q", *table), slots, collisions


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("sources", nargs="*", help="list files or http(s) URLs")
    ap.add_argument("--default", action="store_true",
                    help="use the built-in source list (downloads them)")
    ap.add_argument("--print-sources", action="store_true",
                    help="print the built-in sources and exit")
    ap.add_argument("-o", "--output", default=str(
        Path(__file__).resolve().parent.parent /
        "netsurf-all-3.11/netsurf/frontends/kolibrios/res/adblock.dat"))
    args = ap.parse_args()

    if args.print_sources:
        for s in DEFAULT_SOURCES:
            print(s)
        return 0

    sources = list(args.sources)
    if args.default or not sources:
        sources += DEFAULT_SOURCES
    if not sources:
        ap.error("give at least one source, or --default")

    block, allow = set(), set()
    for src in sources:
        n = 0
        for domain, exception in parse(load(src)):
            (allow if exception else block).add(domain)
            n += 1
        print(f"  {n} rules from {src}", file=sys.stderr)

    raw = len(block)
    block -= allow
    block = prune_redundant(block)

    blob, slots, collisions = build_table(block)
    out = Path(args.output)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(blob)

    print(f"{raw} rules -> {len(block)} domains after exceptions and "
          f"parent pruning")
    print(f"table {slots} slots, {len(blob)/1024:.0f} KiB, "
          f"load {len(block)/slots:.2f}, {collisions} probe steps on insert")
    print(f"written to {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
