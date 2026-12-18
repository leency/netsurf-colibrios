/* Turn the css3test data into @supports conditions, so the parser's answers
 * can be checked on the host instead of in the guest.
 *
 * Three of the groups are, underneath, questions the CSS parser answers on
 * its own -- `properties` and `values` ask whether a declaration parses,
 * `selectors` whether a selector does -- and hosttools/qtest.exe asks exactly
 * those through css_supports(). That covers most of the suite with a one
 * second turnaround and no boot.
 *
 * The remaining groups (interfaces, @rules, descriptors, media queries) need
 * a DOM and are only answerable in the browser.
 *
 *   hosttools/qtest.exe --props > props.txt
 *   node tools/css3conds.mjs props.txt > conds.txt
 *   hosttools/qtest.exe conds.txt > answers.txt
 *   node tools/css3conds.mjs props.txt --report answers.txt
 */
import fs from 'fs';
import path from 'path';

const HERE = path.dirname(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, '$1'));
const DIR = path.join(HERE, '..', 'tests', 'css3test');
const url = 'file:///' + path.join(DIR, 'tests.js').replace(/\\/g, '/');
const { default: Specs } = await import(url);

/* csstest.js skips the CSS 2.2 specs unless asked for them. Matching that
 * keeps the counts here comparable with the score the page shows. */
const DEFAULT_FILTER_ONLY = true;

/* The property names the engine has, from `qtest.exe --props`.
 *
 * Supports.property() decides whether a property exists by looking for its
 * camelCase spelling on a style object, and the `values` group *removes* the
 * ones that are missing before scoring -- so a value tried against six
 * properties of which we have two is scored out of two, not six. Without this
 * list the report would blame values for properties we never claimed. */
const known = new Set(
	fs.readFileSync(process.argv[2], 'utf8').split('\n').map((s) => s.trim()).filter(Boolean),
);

function conditions() {
	const out = [];

	for (const specId in Specs) {
		const S = Specs[specId];
		if (DEFAULT_FILTER_ONLY && S.status && S.status['first-snapshot'] === 2.2) continue;

		const each = (group, fn) => {
			const g = S[group];
			if (!g) return;
			for (const feature in g) {
				if (feature === 'properties' && group === 'values') continue;
				const h = g[feature];
				let tests = (h && !Array.isArray(h) && h.tests !== undefined) ? h.tests : h;
				tests = Array.isArray(tests) ? tests : [tests];
				for (const t of tests) {
					if (!t) continue;
					fn(feature, t, g);
				}
			}
		};

		/* `properties`: the feature is the property, the test its
		 * value. A property we do not have fails every one of its
		 * values, and says so rather than being silently dropped --
		 * that is the honest reading of Supports.value(). */
		each('properties', (property, value) => {
			out.push({ spec: specId, group: 'properties', feature: property, test: value,
				   missing: !known.has(property),
				   cond: '(' + property + ': ' + value + ')' });
		});

		/* `values`: one value tried against every property in the
		 * group's list, scored as the fraction that accept it -- of
		 * the properties the engine actually has. */
		each('values', (feature, value, g) => {
			const props = (S.values[feature] && S.values[feature].properties) || g.properties || [];
			const have = props.filter((p) => known.has(p));
			if (have.length === 0) {
				/* Every property spliced out: csstest.js scores
				 * this zero, with no declaration to try. */
				out.push({ spec: specId, group: 'values', feature, test: value,
					   missing: true, cond: '(color: red)' });
				return;
			}
			for (const property of have) {
				out.push({ spec: specId, group: 'values', feature, test: value, property,
					   cond: '(' + property + ': ' + value + ')' });
			}
		});

		each('selectors', (feature, sel) => {
			out.push({ spec: specId, group: 'selectors', feature, test: sel,
				   cond: 'selector(' + sel + ')' });
		});

		each('declaration', (feature, decl) => {
			out.push({ spec: specId, group: 'declaration', feature, test: decl,
				   cond: '(' + decl + ')' });
		});
	}

	return out;
}

const conds = conditions();

if (process.argv[3] === '--report') {
	const answers = fs.readFileSync(process.argv[4], 'utf8').split('\n')
		.filter((l) => l.length > 0)
		.map((l) => l.split('\t'));

	if (answers.length !== conds.length) {
		throw new Error('answer count ' + answers.length + ' != condition count ' + conds.length);
	}

	/* A `values` test is one test however many properties it tries, so the
	 * per-property answers are folded back before anything is counted. */
	const byTest = new Map();
	conds.forEach((c, i) => {
		const key = [c.spec, c.group, c.feature, c.test].join('');
		let e = byTest.get(key);
		if (!e) byTest.set(key, (e = { ...c, pass: 0, total: 0, failedOn: [] }));
		e.total++;
		if (!c.missing && answers[i][0] === '1') e.pass++;
		else e.failedOn.push(c.property || c.cond);
	});

	const rows = [...byTest.values()];
	const green = rows.filter((r) => r.pass === r.total).length;
	const bySpec = new Map();
	const byFeature = new Map();

	for (const r of rows) {
		const s = bySpec.get(r.spec) || { pass: 0, total: 0 };
		s.total++; if (r.pass === r.total) s.pass++;
		bySpec.set(r.spec, s);

		if (r.pass !== r.total) {
			const k = r.group + '\t' + r.feature;
			const f = byFeature.get(k) || { n: 0, spec: r.spec, sample: [] };
			f.n++;
			if (f.sample.length < 3) f.sample.push(r.test);
			byFeature.set(k, f);
		}
	}

	console.log('host-checkable tests: %d, passing: %d (%d%%)',
		rows.length, green, Math.round((100 * green) / rows.length));
	console.log('\n-- failing features, by test count --');
	[...byFeature.entries()]
		.sort((a, b) => b[1].n - a[1].n)
		.slice(0, Number(process.argv[5] || 60))
		.forEach(([k, v]) => {
			console.log('%s\t%s\t%s\t[%s]', String(v.n).padStart(4), v.spec, k,
				v.sample.join(' | ').slice(0, 90));
		});
} else {
	process.stdout.write(conds.map((c) => c.cond.replace(/[\r\n]+/g, ' ')).join('\n') + '\n');
}
