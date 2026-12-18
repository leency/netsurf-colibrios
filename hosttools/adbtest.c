/*
 * Host harness for the ad/tracker blocklist matcher.
 *
 * Builds frontends/kolibrios/kolibri_adblock.c straight from source against
 * a table this test generates with tools/build-adblock.py, so the two halves
 * of the format -- the Python writer and the C reader -- are checked against
 * each other without booting ColibriOS. A silent disagreement between the
 * two hash implementations looks exactly like "the list does not work", and
 * on the target that is a page of NSDBG.TXT away from being noticed.
 *
 * Run through build-adbtest.sh, which generates adblock.dat first.
 */

#include <stdio.h>
#include <string.h>

#include "kolibrios/kolibri_adblock.h"

char **respaths;

void nsk_log(const char *s)
{
	fputs(s, stderr);
}

static int fails;

static void t(const char *host, const char *doc, int want)
{
	int got = nsk_adblock_check(host, strlen(host),
				    doc, doc != NULL ? strlen(doc) : 0);
	if (got != want) {
		printf("FAIL %-30s doc=%-22s got=%d want=%d\n",
		       host, doc != NULL ? doc : "(none)", got, want);
		fails++;
	}
}

int main(void)
{
	char *paths[2] = { ".", NULL };

	respaths = paths;
	if (!nsk_adblock_init()) {
		puts("adbtest: no adblock.dat in cwd");
		return 1;
	}
	printf("domains=%u\n", nsk_adblock_domains());

	/* Listed domains, and anything under them. */
	t("doubleclick.net", "bbc.com", 1);
	t("static.ads.doubleclick.net", "bbc.com", 1);
	t("DoubleClick.NET", "bbc.com", 1);
	t("doubleclick.net.", "bbc.com", 1);	/* trailing root dot */
	t("scorecardresearch.com", "bbc.com", 1);
	t("tracker.co.uk", "bbc.com", 1);
	t("cdn.tracker.co.uk", "bbc.com", 1);	/* pruned as redundant */

	/* An @@ exception in the source list wins. */
	t("ads.example.com", "bbc.com", 0);

	/* Suffix matching must stop at label boundaries. */
	t("notdoubleclick.net", "bbc.com", 0);
	t("xdoubleclick.net", "bbc.com", 0);
	t("doubleclick.net.evil.example", "bbc.com", 0);
	t("net", "bbc.com", 0);
	t("co.uk", "bbc.com", 0);

	/* First party is never blocked, however listed. */
	t("bbc.com", "bbc.com", 0);
	t("doubleclick.net", NULL, 0);		/* user typed it */
	t("ad.doubleclick.net", "doubleclick.net", 0);
	t("ad.doubleclick.net", "www.doubleclick.net", 0);

	/* Degenerate input. */
	t("", "bbc.com", 0);
	t(".", "bbc.com", 0);

	nsk_adblock_set_enabled(false);
	t("doubleclick.net", "bbc.com", 0);
	nsk_adblock_set_enabled(true);
	t("doubleclick.net", "bbc.com", 1);

	printf("blocked=%u fails=%d\n", nsk_adblock_blocked(), fails);
	return fails != 0;
}
