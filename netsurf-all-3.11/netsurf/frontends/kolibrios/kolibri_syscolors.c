/*
 * Browser chrome colours taken from the ColibriOS system palette.
 *
 * Kernel fn 48.3 fills a 40-byte table of 0x00RRGGBB values; libnsfb wants
 * 0xAABBGGRR, so every entry is byte-swapped on the way in. That is the only
 * transformation: entries are used verbatim, exactly as WebView and the rest
 * of the C-- applications use `sc`.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "kolibrios/kolibri_syscolors.h"

/* Light-skin defaults, in libnsfb order. Kept as the pre-init value so widgets
 * built before nsk_syscolours_init() (and any kernel that refuses fn 48.3)
 * still get something sane. */
struct nsk_syscolours nsk_col = {
	.nonset1	= 0xFF000000,
	.taskbar	= 0xFFCCDDDD,
	.dark		= 0xFFAAAAAA,
	.light		= 0xFFFFFFFF,
	.title		= 0xFF000000,
	.work		= 0xFFDDDDDD,
	.button		= 0xFFDDDDDD,
	.button_text	= 0xFF000000,
	.work_text	= 0xFF000000,
	.line		= 0xFF999999,
	.lightest	= 0xFFFFFFFF,
};

/* Alpha-blend `over` onto `base`, `a` being how much of `base` survives (so
 * a == 255 is `base` untouched, a == 0 is `over`). Channel positions do not
 * matter -- each byte is mixed against the byte in the same place -- so this
 * works on the kernel's order and on libnsfb's alike. The two halves are
 * divided separately, as C--'s MixColors() does, so the result matches the
 * shade the rest of the desktop uses to the last unit.
 *
 * The alpha byte is not mixed: both operands are opaque here and the caller
 * puts it back. */
static uint32_t mix_colours(uint32_t base, uint32_t over, unsigned int a)
{
	unsigned int na = 255 - a;
	uint32_t out = 0;
	unsigned int shift;

	for (shift = 0; shift < 24; shift += 8) {
		unsigned int c = ((base >> shift) & 0xFF) * a / 255 +
				 ((over >> shift) & 0xFF) * na / 255;

		out |= (uint32_t)c << shift;
	}

	return out;
}

bool nsk_skin_is_dark(void)
{
	uint32_t c = nsk_col.work;

	return ((c & 0xFF) + ((c >> 8) & 0xFF) + ((c >> 16) & 0xFF)) / 3 < 128;
}

/* The lit tone the active tab is topped off with. Recomputed whenever the
 * palette changes: it is derived from two entries of it. */
static void derive_lightest(void)
{
	nsk_col.lightest = 0xFF000000u |
		mix_colours(nsk_col.light, 0x00FFFFFFu,
			    nsk_skin_is_dark() ? 155 + 20 : 20);
}

/* 0x00RRGGBB -> 0xFFBBGGRR */
static uint32_t kos_to_nsfb(uint32_t kos)
{
	return 0xFF000000u |
		((kos & 0x0000FFu) << 16) |
		 (kos & 0x00FF00u) |
		((kos & 0xFF0000u) >> 16);
}

bool nsk_syscolours_refresh(struct nsk_syscolours *old)
{
	*old = nsk_col;
	nsk_syscolours_init();
	return memcmp(old, &nsk_col, sizeof(*old)) != 0;
}


void nsk_syscolours_init(void)
{
	/* Same layout as C-- struct COLORS (programs/cmm/lib/system.h). */
	uint32_t tbl[10] = { 0 };
	/* ebx is the subfunction on the way in and untouched on the way out,
	 * but GCC has been seen keeping it live across int 0x40 elsewhere in
	 * this frontend, so mark it "+b" rather than an input. */
	uint32_t sub = 3;
	unsigned int i;

	__asm__ __volatile__ ("int $0x40"
			      : "+b"(sub)
			      : "a"(48), "c"(tbl), "d"(sizeof(tbl))
			      : "memory");

	/* A kernel without the call leaves the buffer as we found it; an
	 * all-zero table would mean black-on-black chrome. */
	if (tbl[5] == 0 && tbl[6] == 0 && tbl[8] == 0)
		return;			/* keep the built-in defaults */

	for (i = 0; i < 10; i++)
		tbl[i] = kos_to_nsfb(tbl[i]);

	nsk_col.nonset1     = tbl[0];
	nsk_col.taskbar     = tbl[1];
	nsk_col.dark        = tbl[2];
	nsk_col.light       = tbl[3];
	nsk_col.title       = tbl[4];
	nsk_col.work        = tbl[5];
	nsk_col.button      = tbl[6];
	nsk_col.button_text = tbl[7];
	nsk_col.work_text   = tbl[8];
	nsk_col.line        = tbl[9];

	derive_lightest();
}
