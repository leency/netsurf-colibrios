/* Host harness: hubbub's named-entity table.
 *
 * html5test's tokenizer probe asks for six entities by name and compares the
 * exact code points. The table is generated (entities.inc), so the only way to
 * know what it actually holds is to walk it -- this links the shipped
 * entities.c and drives its step-wise search directly.
 *
 *   ./build-enttest.sh && ./enttest.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#define UNUSED(x) ((void)(x))
#define SLEN(s) (sizeof((s)) - 1)

#include <hubbub/errors.h>

#include "../netsurf-all-3.11/libhubbub/src/tokeniser/entities.c"

struct probe { const char *name; uint32_t want; };

int main(void)
{
	/* Exactly what html5test asks for, plus a couple of controls. */
	static const struct probe probes[] = {
		{ "lang;",       0x27E8 },
		{ "rang;",       0x27E9 },
		{ "apos;",       0x0027 },
		{ "ImaginaryI;", 0x2148 },
		{ "Kopf;",       0x1D542 },
		{ "notinva;",    0x2209 },
		{ "amp;",        0x0026 },
		{ "nbsp;",       0x00A0 },
	};
	int bad = 0;
	size_t i;

	for (i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
		const char *p = probes[i].name;
		int32_t ctx = -1;
		uint32_t cp = 0;
		hubbub_error err = HUBBUB_INVALID;

		while (*p != '\0') {
			err = hubbub_entities_search_step((uint8_t) *p, &cp,
							  &ctx);
			if (err == HUBBUB_INVALID) {
				break;
			}
			p++;
		}

		if (err != HUBBUB_OK) {
			printf("MISS  &%-12s not in the table (want U+%04X)\n",
			       probes[i].name, probes[i].want);
			bad++;
		} else if (cp != probes[i].want) {
			printf("WRONG &%-12s -> U+%04X, want U+%04X\n",
			       probes[i].name, cp, probes[i].want);
			bad++;
		} else {
			printf("ok    &%-12s -> U+%04X\n",
			       probes[i].name, cp);
		}
	}

	printf("\n%d of %d wrong\n", bad,
	       (int)(sizeof(probes) / sizeof(probes[0])));
	return bad != 0;
}
