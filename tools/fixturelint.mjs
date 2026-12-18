/* Syntax-check the inline scripts of every fixture in tests/.
 *
 * A fixture whose script does not parse shows "running..." for ever and
 * reads exactly like the feature under test being broken. tests/slotchange
 * and tests/slotfwd sat like that: both had a literal newline inside a
 * single-quoted string, which is how a `\n` written through an unquoted
 * shell heredoc arrives (the heredoc eats the backslash). The browser said
 * `SyntaxError: unexpected end of string` in its log and the page said
 * nothing at all.
 *
 *   node tools/fixturelint.mjs [dir]        (default: tests)
 *
 * Exits non-zero if anything failed to parse. Inline scripts only --
 * `<script src=...>` is somebody else's file.
 */
import { readdirSync, readFileSync } from 'node:fs';
import { join, extname } from 'node:path';
import vm from 'node:vm';

const dir = process.argv[2] || 'tests';
const SCRIPT = /<script\b([^>]*)>([\s\S]*?)<\/script\s*>/gi;

function scripts(html) {
  const out = [];
  let m;

  SCRIPT.lastIndex = 0;
  while ((m = SCRIPT.exec(html)) !== null) {
    const attrs = m[1];

    if (/\bsrc\s*=/i.test(attrs)) {
      continue;           /* an external file, not ours to parse */
    }
    if (/\btype\s*=/i.test(attrs) &&
        !/\btype\s*=\s*["']?(module|text\/javascript|application\/javascript)["']?/i.test(attrs)) {
      continue;           /* importmap, template, x-whatever */
    }
    out.push({
      module: /\btype\s*=\s*["']?module["']?/i.test(attrs),
      /* Keep the offset so a reported line number matches the file. */
      line: html.slice(0, m.index).split('\n').length,
      code: m[2]
    });
  }

  return out;
}

function check(code, isModule) {
  try {
    if (isModule) {
      new vm.SourceTextModule(code);
    } else {
      new vm.Script(code);
    }
    return null;
  } catch (e) {
    return e.message;
  }
}

let bad = 0;
let seen = 0;

for (const name of readdirSync(dir).sort()) {
  const ext = extname(name).toLowerCase();
  const path = join(dir, name);
  let text;

  if (ext !== '.html' && ext !== '.htm' && ext !== '.js' && ext !== '.mjs') {
    continue;
  }
  try {
    text = readFileSync(path, 'utf8');
  } catch {
    continue;
  }

  const blocks = (ext === '.js' || ext === '.mjs') ?
    [{ module: ext === '.mjs' || /^\s*(import|export)\b/m.test(text),
       line: 1, code: text }] :
    scripts(text);

  for (const b of blocks) {
    seen++;
    /* A module needs --experimental-vm-modules; without it, fall back to
     * parsing it as a script, which still catches an unterminated string. */
    let err = check(b.code, b.module && typeof vm.SourceTextModule === 'function');

    if (err && b.module && typeof vm.SourceTextModule !== 'function') {
      err = /import|export/.test(err) ? null : err;
    }
    if (err) {
      bad++;
      console.log(`FAIL ${path}:${b.line}: ${err}`);
    }
  }
}

console.log(`${seen} inline scripts, ${bad} failed to parse`);
process.exit(bad ? 1 : 0);
