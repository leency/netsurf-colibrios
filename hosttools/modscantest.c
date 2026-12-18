/* Host harness for the ES module import scanner lifted out of
 * content/handlers/html/module.c.  Checks that the specifiers it reports for a
 * source are exactly the ones expected -- no more (a false positive costs a
 * doomed fetch) and no fewer (a miss means the module fails to link). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#include "scan.inc"  /* extracted from content/handlers/html/module.c */

static char found[64][256];
static int nfound;

/* A dynamic import() is reported with a '?' in front: module.c fetches the
 * static ones up front and leaves those to the import itself, so the test
 * has to see which is which. */
static void collect(void *pw, const char *spec, size_t len, bool dynamic)
{
	size_t at = 0;

	(void) pw;
	if (nfound >= 64 || len + 1 >= 256) {
		return;
	}
	if (dynamic) {
		found[nfound][at++] = '?';
	}
	memcpy(found[nfound] + at, spec, len);
	found[nfound][at + len] = '\0';
	nfound++;
}

static int failures;

static void check(const char *what, const char *src, const char *expect)
{
	char got[1024];
	int i;

	nfound = 0;
	module_scan_imports((const uint8_t *)src, strlen(src), collect, NULL);

	got[0] = '\0';
	for (i = 0; i < nfound; i++) {
		if (i) {
			strcat(got, "|");
		}
		strcat(got, found[i]);
	}

	if (strcmp(got, expect) != 0) {
		printf("FAIL %-28s expected [%s] got [%s]\n",
		       what, expect, got);
		failures++;
	} else {
		printf("ok   %-28s [%s]\n", what, got);
	}
}

int main(void)
{
	check("bare import", "import 'a.js';", "a.js");
	check("default import",
	      "import x from \"./a.js\";", "./a.js");
	check("named import",
	      "import { a, b as c } from './a.js'", "./a.js");
	check("namespace import",
	      "import * as ns from './a.js'", "./a.js");
	check("mixed import",
	      "import d, { a as b } from './a.js'", "./a.js");
	check("multiline import",
	      "import {\n  a,\n  b\n} from './a.js'", "./a.js");
	check("two imports",
	      "import 'a.js'\nimport 'b.js'", "a.js|b.js");
	check("export from",
	      "export { a } from './a.js';", "./a.js");
	check("export star from",
	      "export * from './a.js';", "./a.js");
	check("export ns from",
	      "export * as n from './a.js';", "./a.js");

	check("export local only",
	      "export { a };\nvar s = 'not-a-module';", "");
	check("export default fn",
	      "export default function () { return 'nope'; }", "");
	check("export const",
	      "export const x = 'nope';", "");

	check("dynamic import",
	      "import('./lazy.js').then(f)", "?./lazy.js");
	check("dynamic import spaced",
	      "import( './lazy.js' )", "?./lazy.js");
	check("computed dynamic import",
	      "import(base + '/x.js')", "");
	check("import.meta",
	      "const u = import.meta.url;", "");

	check("import in line comment",
	      "// import 'no.js'\nimport 'yes.js'", "yes.js");
	check("import in block comment",
	      "/* import 'no.js' */ import 'yes.js'", "yes.js");
	check("import in string",
	      "var s = \"import 'no.js'\";\nimport 'yes.js'", "yes.js");
	check("import in template",
	      "var s = `import 'no.js'`;\nimport 'yes.js'", "yes.js");
	check("import in regex",
	      "var r = /import 'no.js'/;\nimport 'yes.js'", "yes.js");
	check("regex with slashes",
	      "var r = /a\\/\\/b/; import 'yes.js'", "yes.js");
	check("regex charclass slash",
	      "var r = /[/]/; import 'yes.js'", "yes.js");
	check("division then import",
	      "var q = a / b / c;\nimport 'yes.js'", "yes.js");
	check("identifier named import",
	      "obj.import('no.js'); imports('no.js');", "");
	check("property named export",
	      "x.export = 1; var exported = 2;", "");
	check("escaped quote in string",
	      "var s = 'it\\'s import \"no.js\"';\nimport 'yes.js'",
	      "yes.js");

	check("realistic bundle",
	      "import React from 'react';\n"
	      "import { render } from \"./render.mjs\";\n"
	      "export * from './util.mjs';\n"
	      "const lazy = () => import('./page.mjs');\n"
	      "export default function App() { return '<div/>'; }\n",
	      "react|./render.mjs|./util.mjs|?./page.mjs");

	printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "PASSED",
	       failures);

	return failures != 0;
}
