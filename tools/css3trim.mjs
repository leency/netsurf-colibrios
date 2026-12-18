/* Build tests/css3test/tests.js from tests-full.js by dropping tests that
 * cannot tell us anything about this port.
 *
 * Two exclusions, both from Leency:
 *   1. Every test the reference browser fails. Chrome scores 71%; the missing
 *      29% is unshipped CSS (anchor positioning, Houdini, regions, ...) that no
 *      engine passes, so leaving it in only compresses the scale we care about.
 *   2. border-radius, which this port does not intend to paint.
 *
 * The reference run comes from tests/_results/<ref>.txt, written by
 * collect.js through tools/testsrv.py -- so re-running it against a newer
 * Chrome regenerates the exclusion set rather than hand-editing a list.
 *
 *   node tools/css3trim.mjs [reference-name]   (default: chrome-full)
 */
import fs from 'fs';
import path from 'path';

const HERE = path.dirname(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, '$1'));
const DIR = path.join(HERE, '..', 'tests', 'css3test');
const REF = process.argv[2] || 'chrome-full';

const url = 'file:///' + path.join(DIR, 'tests-full.js').replace(/\\/g, '/');
const { default: Specs } = await import(url);

/* ---- reference results ------------------------------------------------ */

/* A fresh upload wins, so re-running the reference browser is enough to
 * refresh the exclusions; the checked-in copy keeps the build reproducible
 * without one. */
const candidates = [
	path.join(HERE, '..', 'tests', '_results', REF + '.txt'),
	path.join(HERE, '..', 'tests', 'css3test', REF + '.txt'),
];
const refPath = candidates.find((p) => fs.existsSync(p));
if (!refPath) throw new Error('no reference results: tried\n  ' + candidates.join('\n  '));
const raw = fs.readFileSync(refPath, 'utf8').split('\n');
const unesc = (s) => s.replace(/\\n/g, '\n').replace(/\\t/g, '\t').replace(/\\\\/g, '\\');

const refFail = new Set();
let refSeen = 0;
for (const line of raw) {
	if (!line || line[0] === '#') continue;
	const f = line.split('\t');
	if (f.length < 5) continue;
	refSeen++;
	if (Number(f[4]) < 1) {
		refFail.add([unesc(f[0]), unesc(f[1]), unesc(f[2]), unesc(f[3])].join(''));
	}
}
if (refSeen === 0) throw new Error('no results in ' + refPath);

/* ---- exclusions ------------------------------------------------------- */

/* Every radius longhand and shorthand, logical forms included. */
const isRadius = (name) => /(^|-)radius$/.test(name);

/* Whole specifications that cannot say anything about this port, whichever
 * way they score. Grouped by the reason they are out. */
const DROP_SPECS = new Set([
	/* Animation machinery: no timeline, no compositor, not planned. */
	'css-animation-1', 'css-animation-2', 'css-animation-worklet-1',
	'css-transitions-1', 'css-transitions-2',
	'css-easing-1', 'css-easing-2',
	'web-animations-1', 'web-animations-2',
	'scroll-animations-1', 'motion-1',
	'css-view-transitions-1', 'css-view-transitions-2',
	'css-composition-1', 'css-composition-2',
	/* Print / fragmentation: the port does not print. */
	'css-page-3', 'css-break-3', 'css-break-4',
	/* Chrome-of-this-quarter exotica: anchor positioning, calc-size()/if(),
	 * corner-shape. Nobody else ships them either. */
	'css-anchor-position-1', 'css-values-5', 'css-borders-4',
	/* Heavy raster effects and the SVG presentation cascade: masking,
	 * filters, CSS fill/stroke. SVG paints through libsvgtiny, which reads
	 * presentation attributes, not the CSS cascade. */
	'css-masking-1', 'filter-effects-1', 'filter-effects-2',
	'css-shapes-1', 'css-shapes-2', 'fill-stroke-3',
	'svg2-painting', 'svg2-geometry', 'svg2-interact', 'svg2-text',
	'svg2-pServers', 'svg2-coords', 'svg2-paths',
	/* Scrolling behaviour, not rendering. */
	'css-scroll-snap-1', 'css-scroll-snap-2', 'css-overscroll-1',
	'css-scroll-anchoring-1', 'css-scrollbars-1',
	/* JS API surfaces and platform features with no CSS to render. */
	'css-typed-om-1', 'css-paint-api-1', 'css-layout-api-1',
	'css-properties-values-api-1', 'css-highlight-api-1',
	'css-font-loading-3', 'resize-observer-1',
	'css-containment-1', 'css-containment-2', 'css-containment-3',
	'css-will-change-1', 'css-viewport-1',
	'mathml-core', 'webvtt', 'compat', 'html', 'fullscreen',
	'webxr-dom-overlays-1', 'pointerevents-1', 'pointerevents-3',
]);

/* The `interfaces` group tests JS constructors on window, not CSS. Most of
 * it goes with the specs above; what remains is kept only where real pages
 * lean on it for feature detection and late-CSS work -- CSS.supports(),
 * matchMedia, styleSheets/CSSRule, getComputedStyle. */
const INTERFACE_KEEP = new Set(['cssom-1', 'cssom-view-1', 'css-conditional-3']);

const GROUPS = ['values', 'properties', 'descriptors', 'selectors',
		'declaration', '@rules', 'interfaces', 'Media queries'];

const stat = { chrome: 0, radius: 0, spec: 0, iface: 0, kept: 0, features: 0, specs: 0 };

for (const specId of Object.keys(Specs)) {
	const S = Specs[specId];

	if (DROP_SPECS.has(specId)) {
		for (const what of GROUPS) {
			const g = S[what];
			if (!g) continue;
			for (const feature of Object.keys(g)) {
				if (feature === 'properties' && what === 'values') continue;
				const h = g[feature];
				let t = (h && !Array.isArray(h) && h.tests !== undefined) ? h.tests : h;
				t = Array.isArray(t) ? t : [t];
				stat.spec += t.filter(Boolean).length;
			}
		}
		delete Specs[specId];
		continue;
	}

	for (const what of GROUPS) {
		const g = S[what];
		if (!g) continue;

		if (what === 'interfaces' && !INTERFACE_KEEP.has(specId)) {
			for (const feature of Object.keys(g)) {
				const h = g[feature];
				let t = (h && !Array.isArray(h) && h.tests !== undefined) ? h.tests : h;
				t = Array.isArray(t) ? t : [t];
				stat.iface += t.filter(Boolean).length;
			}
			delete S[what];
			continue;
		}

		for (const feature of Object.keys(g)) {
			/* The `values` group keeps its property list under this key
			 * rather than as a feature of its own. */
			if (feature === 'properties' && what === 'values') {
				const before = g.properties.length;
				g.properties = g.properties.filter((p) => !isRadius(p));
				stat.radius += before - g.properties.length;
				continue;
			}

			const holder = g[feature];
			const inObject = holder && !Array.isArray(holder) && holder.tests !== undefined;
			let tests = inObject ? holder.tests : holder;
			tests = Array.isArray(tests) ? tests : [tests];

			if (what === 'properties' && isRadius(feature)) {
				stat.radius += tests.length;
				delete g[feature];
				continue;
			}

			const keep = tests.filter((t) => {
				/* csstest.js's own loop stops at a falsy test. */
				if (!t) return false;
				if (refFail.has([specId, what, feature, t].join(''))) {
					stat.chrome++;
					return false;
				}
				stat.kept++;
				return true;
			});

			if (keep.length === 0) {
				delete g[feature];
				continue;
			}
			stat.features++;
			if (inObject) holder.tests = keep;
			else g[feature] = keep;
		}

		const left = Object.keys(g).filter((k) => !(k === 'properties' && what === 'values'));
		if (left.length === 0) delete S[what];
	}

	if (!GROUPS.some((g) => S[g])) delete Specs[specId];
	else stat.specs++;
}

/* ---- emit ------------------------------------------------------------- */

/* JSON.stringify would drop the `interface:` callbacks a few specs use to
 * reach a CSSOM object the generic path cannot find. */
function ser(v, ind) {
	const p = '\t'.repeat(ind);
	const p2 = '\t'.repeat(ind + 1);
	if (typeof v === 'function') return v.toString().replace(/\n\t*/g, '\n' + p2);
	if (v === null || v === undefined) return 'null';
	if (Array.isArray(v)) {
		if (v.length === 0) return '[]';
		return '[\n' + v.map((x) => p2 + ser(x, ind + 1)).join(',\n') + '\n' + p + ']';
	}
	if (typeof v === 'object') {
		const k = Object.keys(v);
		if (k.length === 0) return '{}';
		return '{\n' + k.map((key) => p2 + JSON.stringify(key) + ': ' + ser(v[key], ind + 1)).join(',\n') +
			'\n' + p + '}';
	}
	return JSON.stringify(v);
}

const header =
	'/* GENERATED by tools/css3trim.mjs -- do not edit by hand.\n' +
	' *\n' +
	' * css3test data minus everything that cannot say anything about this port:\n' +
	' * tests the reference browser (' + REF + ') fails, border-radius, and the\n' +
	' * spec/interface exclusions listed in css3trim.mjs. The untouched original\n' +
	' * is tests-full.js; regenerate with `node tools/css3trim.mjs`.\n' +
	' *\n' +
	' * dropped: ' + stat.chrome + ' reference failures, ' + stat.radius + ' border-radius,\n' +
	' *          ' + stat.spec + ' in out-of-scope specs, ' + stat.iface + ' interface probes\n' +
	' * kept:    ' + stat.kept + ' tests in ' + stat.features + ' features across ' + stat.specs + ' specs\n' +
	' */\n';

fs.writeFileSync(path.join(DIR, 'tests.js'), header + 'export default ' + ser(Specs, 0) + ';\n');
console.log(stat);
