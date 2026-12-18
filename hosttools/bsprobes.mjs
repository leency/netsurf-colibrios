/* Build hosttools/bsprobes.tsv -- the probe list bstest.exe answers.
 *
 * browserscore.dev keeps its test corpus as 155 ES modules under
 * /features/features/, one per spec, each default-exporting an object of the
 * shape { properties: {name: {tests: [value, ...]}}, selectors: {...}, ... }.
 * Fetching and importing them is the whole job: the modules are data, not
 * code, and only one of them imports anything (css2-box.js needs util.js).
 *
 * Usage (needs network the first time; the cache directory is reused after):
 *   node bsprobes.mjs [outfile]
 *
 * Emits `p`/`v`/`s` rows for the three question types the suite answers via
 * CSS.supports(). The other buckets -- units, at-rules, media queries, JS
 * globals -- go through Typed OM, stylesheet insertion and matchMedia instead,
 * so they are not css_supports() questions and are deliberately absent.
 */
import fs from 'fs';
import path from 'path';

const BASE = 'https://browserscore.dev';
const CACHE = path.join(import.meta.dirname, 'bscache');
const OUT = process.argv[2] ||
	path.join(import.meta.dirname, 'bsprobes.tsv');

async function cached(rel) {
	const file = path.join(CACHE, rel.replace(/\//g, '_'));

	if (fs.existsSync(file) && fs.statSync(file).size > 0) {
		return fs.readFileSync(file, 'utf8');
	}

	const res = await fetch(BASE + '/' + rel);

	if (!res.ok) {
		throw new Error(rel + ': HTTP ' + res.status);
	}

	const text = await res.text();

	/* Netlify answers a missing path with a 200 HTML error page, so a
	 * wrong path shows up as a module that will not parse rather than as
	 * a fetch failure. Catch it here, where the path is still in hand. */
	if (text.startsWith('<!DOCTYPE')) {
		throw new Error(rel + ': got the 404 page, not a module');
	}

	fs.mkdirSync(CACHE, { recursive: true });
	fs.writeFileSync(file, text);

	return text;
}

const index = await cached('features/specs.js');
const files = [...index.matchAll(/'\.\/features\/([^']+)'/g)].map(m => m[1]);

if (files.length === 0) {
	throw new Error('specs.js listed no feature modules');
}

/* The modules are imported, not parsed: `tests` arrays are built by repeat()
 * and combine() in a couple of specs, so the values only exist after the
 * module has run. */
fs.mkdirSync(CACHE, { recursive: true });
fs.writeFileSync(path.join(CACHE, 'util.js'), await cached('features/util.js'));

const specs = {};

for (const f of files) {
	const text = await cached('features/features/' + f);
	const dest = path.join(CACHE, f);

	fs.writeFileSync(dest, text.replace("'../util.js'", "'./util.js'"));

	const mod = await import('file://' + dest.replace(/\\/g, '/'));

	specs[f.replace(/\.js$/, '')] = mod.default;
}

const rows = [];
const clean = s => String(s).replace(/[\t\r\n]+/g, ' ');

for (const [id, spec] of Object.entries(specs)) {
	for (const [prop, def] of Object.entries(spec.properties || {})) {
		/* A group is a heading over other properties, not a property. */
		if (def && def.isGroup) {
			continue;
		}

		rows.push(['p', id + '|' + prop, clean(prop)].join('\t'));

		const t = Array.isArray(def && def.tests) ? def.tests :
			(typeof (def && def.tests) === 'string' ? [def.tests] : []);

		for (const v of t) {
			if (typeof v === 'string') {
				rows.push(['v', id + '|' + prop + '|' + v,
					   clean(prop), clean(v)].join('\t'));
			}
		}
	}

	for (const [sel, def] of Object.entries(spec.selectors || {})) {
		const t = Array.isArray(def && def.tests) ? def.tests :
			(typeof (def && def.tests) === 'string' ? [def.tests] : []);

		/* Feature.testSelf() probes the FIRST entry of an old-style
		 * `tests` array rather than the feature id, which for the
		 * parenthesised pseudos is the difference between a real
		 * question and a malformed one: the id is `::part()`, and what
		 * the suite actually asks is `::part(label)`. Probing the id
		 * scores every such selector false no matter what the engine
		 * does. The remaining entries are the feature's children and
		 * are probed in their own right. */
		rows.push(['s', id + '|' + sel,
			   clean(t.length > 0 && typeof t[0] === 'string' ?
				 t[0] : sel)].join('\t'));

		for (const v of t.slice(1)) {
			if (typeof v === 'string') {
				rows.push(['s', id + '|' + sel + '|' + v,
					   clean(v)].join('\t'));
			}
		}
	}
}

fs.writeFileSync(OUT, rows.join('\n') + '\n');

const n = { p: 0, v: 0, s: 0 };
for (const r of rows) n[r[0]]++;

console.log('specs %d, probes %d (p=%d v=%d s=%d) -> %s',
	    Object.keys(specs).length, rows.length, n.p, n.v, n.s, OUT);
