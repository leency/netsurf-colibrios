/* Keep tests/css3test/installer-check.html honest.
 *
 * That page tests a copy of the CSSStyleDeclaration accessor installer from
 * polyfill.js, because the real one cannot run outside the browser build. A
 * copy that has drifted from the original tests nothing while still reporting
 * ALL PASS, which is worse than no test at all -- so the two are compared
 * here, on the parts that carry behaviour.
 *
 *   node tools/checkinstaller.mjs
 */
import fs from 'fs';
import path from 'path';

const HERE = path.dirname(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, '$1'));
const SRC = path.join(HERE, '..', 'netsurf-all-3.11', 'netsurf', 'content',
		      'handlers', 'javascript', 'duktape', 'polyfill.js');
const COPY = path.join(HERE, '..', 'tests', 'css3test', 'installer-check.html');

/* From `function camel(` to the end of the IIFE.
 *
 * The lines above that are the seam -- the original reaches for the real
 * CSSStyleDeclaration and warns through the polyfill's logger, the copy
 * stands a mock in their place -- and are meant to differ. Everything below
 * is the behaviour under test and must not. */
function installer(text, what) {
	const start = text.indexOf('function camel(name)',
				   text.indexOf('function installStyleProperties()'));
	if (start < 0) throw new Error('no installStyleProperties() body in ' + what);

	const end = text.indexOf('}());', start);
	if (end < 0) throw new Error('unterminated installStyleProperties() in ' + what);

	return text.slice(start, end);
}

/* Comments and blank lines differ by design -- the original explains itself
 * at length, the copy points at it. What must agree is the code. */
function code(text) {
	return text
		.replace(/\/\*[\s\S]*?\*\//g, '')
		.replace(/^\s*\/\/.*$/gm, '')
		.split('\n')
		.map((l) => l.trim())
		.filter(Boolean)
		.join('\n');
}

const a = code(installer(fs.readFileSync(SRC, 'utf8'), 'polyfill.js'));
const b = code(installer(fs.readFileSync(COPY, 'utf8'), 'installer-check.html'));

if (a === b) {
	console.log('installer-check.html matches polyfill.js (%d lines)', a.split('\n').length);
	process.exit(0);
}

const al = a.split('\n');
const bl = b.split('\n');
console.log('installer-check.html has DRIFTED from polyfill.js');
for (let i = 0; i < Math.max(al.length, bl.length); i++) {
	if (al[i] !== bl[i]) {
		console.log('  first difference at line %d', i + 1);
		console.log('    polyfill.js: %s', al[i] === undefined ? '(end)' : al[i]);
		console.log('    check page:  %s', bl[i] === undefined ? '(end)' : bl[i]);
		break;
	}
}
process.exit(1);
