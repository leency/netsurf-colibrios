/* Shared reporter.  Imported by both the external entry point and the inline
 * module in the page, which is the check that the two graphs are one: a second
 * instance would have its own `results` and the counts would not add up.
 */

const results = [];

export function report(name, ok, detail) {
	results.push({ name: name, ok: !!ok });

	const out = document.getElementById("out");
	if (out === null) {
		return;
	}

	const row = document.createElement("div");
	row.className = ok ? "pass" : "fail";
	row.textContent = (ok ? "PASS  " : "FAIL  ") + name +
		(detail ? "  (" + detail + ")" : "");
	out.appendChild(row);

	const failed = results.filter(function (r) { return !r.ok; }).length;
	const tally = document.getElementById("tally");
	tally.textContent = results.length + " checks, " + failed + " failed";
	tally.className = failed ? "fail" : "pass";
}
