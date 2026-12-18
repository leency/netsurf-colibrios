#!/bin/sh
# Swap the sans faces in the resource bundle so a candidate family can be looked
# at in the browser, then rebuild the image.
#
# The port loads faces by fixed filename from res/fonts/ (sans.ttf,
# sans_serif_bold.ttf, ...) because the matching nsoptions default to NULL --
# see fb_new_face() in frontends/kolibrios/font_freetype.c. So trying a
# different family means putting its files under those names, which is what
# this does.
#
#   ./use-font.sh freesans        FreeSans from fonts/freesans/ (all four slots)
#   ./use-font.sh shipped         the original bundled mixture (FreeSans + DejaVu obliques)
#   ./use-font.sh status          report which family is installed
#
# Inter and Noto Sans were candidates too; both were tried, neither was kept,
# and their ~90MB of .ttf is gone. install_family() is still parameterised by
# family, prefix and style names, so dropping another one into fonts/ and adding
# a case is all it takes to evaluate it.
#
# Serif, monospace and emoji faces are left alone in every case.
set -eu
cd "$(dirname "$0")"

FONTS=netsurf-all-3.11/netsurf/frontends/kolibrios/res/fonts
KEEP=fonts/originals
FREESANS=fonts/freesans

# Install a family into the four sans slots. $1 is the directory, $2 the file
# prefix ("Inter", "NotoSans", ...), $3 the style to use for the bold slots.
# The italic style suffix differs between families -- Noto calls the upright
# italic "Italic" and FreeSans calls it "Oblique" -- so it is passed in as $4.
install_family() {
	dir=$1; pre=$2; w=$3; ital=$4
	[ -d "$dir" ] || { echo "no $dir/ directory"; exit 1; }
	for pair in "sans.ttf:Regular" \
		    "sans_serif_bold.ttf:$w" \
		    "sans_serif_italic.ttf:$ital" \
		    "sans_serif_italic_bold.ttf:${w}${ital}"; do
		dst=${pair%%:*}
		style=${pair#*:}
		src="$dir/$pre-$style.ttf"
		[ -f "$src" ] || { echo "missing $src"; exit 1; }
		cp "$src" "$FONTS/$dst"
		echo "  $dst <- $pre-$style.ttf"
	done
}

# Stash the shipped sans faces once, so `freesans` can always get back.
if [ ! -d "$KEEP" ]; then
	mkdir -p "$KEEP"
	for f in sans.ttf sans_serif_bold.ttf sans_serif_italic.ttf \
		 sans_serif_italic_bold.ttf; do
		cp "$FONTS/$f" "$KEEP/$f"
	done
	echo "stashed shipped sans faces in $KEEP/"
fi

name_of() {
	# Print the font's name-table family + subfamily, so `status` reports what
	# is actually installed rather than what we last wrote.
	python - "$1" <<-'EOF'
	import struct, sys
	d = open(sys.argv[1], 'rb').read()
	n = struct.unpack('>H', d[4:6])[0]
	t = {}
	for i in range(n):
	    o = 12 + 16*i
	    t[d[o:o+4].decode('latin1')] = struct.unpack('>II', d[o+8:o+16])
	o = t['name'][0]
	cnt, so = struct.unpack('>HH', d[o+2:o+6])
	got = {}
	for i in range(cnt):
	    r = o + 6 + 12*i
	    pid, eid, lid, nid, ln, off = struct.unpack('>HHHHHH', d[r:r+12])
	    if nid in (1, 2):
	        s = d[o+so+off:o+so+off+ln]
	        try:
	            s = s.decode('utf-16-be') if pid == 3 else s.decode('latin1')
	        except Exception:
	            continue
	        got.setdefault(nid, s)
	print('%s %s' % (got.get(1, '?'), got.get(2, '')))
	EOF
}

case "${1:-status}" in
freesans)
	# GNU FreeFont calls the slanted cut Oblique, not Italic, and ships only
	# one bold weight -- so the bold slot argument is accepted but there is
	# nothing else to pick.
	install_family "$FREESANS" FreeSans "${2:-Bold}" Oblique
	echo "FreeSans installed (all four sans slots)"
	;;
shipped)
	# The mixture that was bundled when use-font.sh first ran: FreeSans
	# upright plus DejaVu obliques. Kept as an escape hatch.
	for f in sans.ttf sans_serif_bold.ttf sans_serif_italic.ttf \
		 sans_serif_italic_bold.ttf; do
		cp "$KEEP/$f" "$FONTS/$f"
		echo "  $f restored"
	done
	echo "original bundled mixture restored"
	;;
status)
	for f in sans.ttf sans_serif_bold.ttf sans_serif_italic.ttf \
		 sans_serif_italic_bold.ttf; do
		printf '  %-26s %8d  %s\n' "$f" \
			"$(wc -c < "$FONTS/$f")" "$(name_of "$FONTS/$f")"
	done
	exit 0
	;;
*)
	sed -n '2,19p' "$0"
	exit 1
	;;
esac

echo
echo "Rebuilding image (no recompile needed -- fonts are resources)..."
./deploy.sh >/dev/null
echo "netsurf311.img ready. Run ./use-font.sh status to confirm."
