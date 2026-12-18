/* Check the generated idna_props.h tables against a reference dump.
 *
 * idna_props.h is a security-relevant allow-list: it decides which code points
 * may appear in a host name at all, so a bad regeneration is not something to
 * discover in the wild.  This walks every code point through the same linear
 * scan utils/idna.c uses and prints "codepoint property" lines, which
 * idna-tables-gen.py's own view of the same data is then diffed against.
 *
 *     ./build-idnatest.sh
 *     ./idnatest.exe > got.txt
 *     python idna-tables-gen.py --dump DerivedGeneralCategory.txt > want.txt
 *     diff got.txt want.txt
 */

#include <stdint.h>
#include <stdio.h>

#include "idna_props.h"

/* Verbatim from utils/idna.c -- the point is to test what it actually does. */
static idna_property cp_property(int32_t cp)
{
	const idna_table *t = idna_derived;

	while (t->p.property) {
		if ((cp >= t->start) && (cp <= t->end)) {
			return t->p.property;
		}
		t++;
	}
	return IDNA_P_DISALLOWED;
}

static idna_unicode_jt jt_property(int32_t cp)
{
	const idna_table *t = idna_joiningtype;

	while (t->p.jt) {
		if ((cp >= t->start) && (cp <= t->end)) {
			return t->p.jt;
		}
		t++;
	}
	return IDNA_UNICODE_JT_U;
}

int main(void)
{
	static const char *const pname[] = {
		"?", "PVALID", "CONTEXTJ", "CONTEXTO", "DISALLOWED", "UNASSIGNED"
	};
	static const char *const jname[] = { "U", "C", "D", "R", "T", "L" };
	int32_t cp;

	for (cp = 0; cp <= 0x10FFFF; cp++) {
		printf("%04X %s %s\n", cp, pname[cp_property(cp)],
		       jname[jt_property(cp)]);
	}
	return 0;
}
