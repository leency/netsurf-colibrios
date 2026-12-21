/* polyfill.js plus its sections, as the browser runs them.
 *
 * Most sections live in quickjs/polyfill/<name>.js. js_newthread() compiles
 * each file on its own into a function, puts them under a hidden key on the
 * global, runs polyfill.js (which calls them by name) and deletes the key.
 *
 *   runPolyfill(vm, ctx, src?)  -- the same in a node vm context
 *   bundle(src?)                -- one script for qjstest concatenations
 *   node tools/polyfillsrc.mjs  -- prints bundle()
 */
import fs from 'fs';
import path from 'path';
import url from 'url';

const here = path.dirname(url.fileURLToPath(import.meta.url));
export const QJS = path.join(here, '..', 'netsurf-all-3.11', 'netsurf',
			     'content', 'handlers', 'javascript', 'quickjs');
export const CORE = path.join(QJS, 'polyfill.js');
const KEY = '\x01\x01NSK_sections';

export function sections() {
	const dir = path.join(QJS, 'polyfill');
	return fs.readdirSync(dir).filter((f) => f.endsWith('.js')).sort()
		.map((f) => ({ name: f.slice(0, -3),
			       src: fs.readFileSync(path.join(dir, f), 'utf8') }));
}

export function runPolyfill(vm, ctx, src) {
	const table = vm.runInContext('({})', ctx);

	for (const s of sections()) {
		table[s.name] = vm.runInContext(s.src, ctx,
			{ filename: 'polyfill/' + s.name + '.js' });
	}
	ctx[KEY] = table;
	try {
		vm.runInContext(src || fs.readFileSync(CORE, 'utf8'), ctx,
				{ filename: 'polyfill.js' });
	} finally {
		delete ctx[KEY];
	}
}

export function bundle(src) {
	let out = '(function () {\nvar t = {};\n';

	for (const s of sections()) {
		out += 't[' + JSON.stringify(s.name) + '] =\n' + s.src + ';\n';
	}
	out += 'globalThis[' + JSON.stringify(KEY) + '] = t;\n})();\n';
	return out + (src || fs.readFileSync(CORE, 'utf8')) +
	       '\ndelete globalThis[' + JSON.stringify(KEY) + '];\n';
}

if (process.argv[1] &&
    import.meta.url === url.pathToFileURL(process.argv[1]).href) {
	process.stdout.write(bundle());
}
