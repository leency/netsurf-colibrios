#!/usr/bin/env python3
"""Write tests/newprops.html from the same table addprops.py works from.

The page checks what parse-level support actually promises and nothing more.
It deliberately does NOT check that anything renders, because nothing does --
see the header comment in any select/properties/<prop>.c. A fixture that
asserted a visual effect here would be asserting a lie, and a fixture that
quietly omitted the question would let the next person assume one.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from newprops import PROPERTIES              # noqa: E402

OUT = os.path.normpath(os.path.join(HERE, '..', 'tests', 'newprops.html'))

HEAD = '''<!DOCTYPE html>
<meta charset="utf-8">
<title>Keyword properties added to libcss</title>
<style>
body { font: 13px sans-serif; margin: 16px; }
h1 { font-size: 18px; margin: 0 0 4px; }
p.note { color: #555; max-width: 70ch; margin: 4px 0 12px; }
#summary { font-size: 22px; font-weight: bold; padding: 8px 12px;
           margin-bottom: 12px; }
.ok { background: #cfc; }
.bad { background: #fcc; }
table { border-collapse: collapse; font-size: 12px; }
th, td { border: 1px solid #bbb; padding: 2px 6px; text-align: left; }
th { background: #eee; position: sticky; top: 0; }
td.y { background: #dfd; }
td.n { background: #fdd; }
td.info { background: #eef; color: #333; }
code { font-family: monospace; }
</style>
<h1>Keyword properties added to libcss</h1>
<p class="note">
These properties are parsed and then dropped: the cascade stores nothing, so
<b>none of them render</b> and <code>getComputedStyle</code> has nothing to
report for them. That is by design -- storing them would grow every element's
computed style for values no layout reads. The last column records that
absence rather than hiding it, so it is <em>not</em> counted as a failure.
</p>
<p class="note">
What is checked: the parser knows each property, accepts its keywords,
<b>rejects</b> a keyword it should not accept (a blanket "yes" would score the
same on browserscore and be worthless), answers the same through
<code>@supports</code> in real stylesheet text as through
<code>CSS.supports</code>, and round-trips a value through CSSOM.
</p>
<div id="summary">running...</div>
<table id="results">
<tr><th>property</th><th>supports<br>(p, inherit)</th><th>accepts<br>keyword</th>
<th>rejects<br>garbage</th><th>@supports<br>agrees</th><th>CSSOM<br>round-trip</th>
<th>CSSOM<br>rejects</th><th>style<br>accessor</th><th>computed<br>(not impl.)</th></tr>
</table>
<script>
var PROPS = %s;

function cell(row, pass, text) {
  var td = row.insertCell(-1);
  td.className = pass === null ? 'info' : (pass ? 'y' : 'n');
  td.textContent = text;
  return pass;
}

/* `@supports` read out of real stylesheet text rather than through the
 * CSSOM entry point. The two share an implementation, and this is the check
 * that they still do. */
function atSupports(decl) {
  var s = document.createElement('style');
  s.textContent = '@supports (' + decl + ') { #atsup-probe { order: 7 } }';
  document.head.appendChild(s);

  var probe = document.getElementById('atsup-probe');
  var matched = getComputedStyle(probe).order === '7';

  document.head.removeChild(s);

  return matched;
}

window.onload = function () {
  var table = document.getElementById('results');
  var pass = 0, fail = 0, failed = [];

  for (var i = 0; i < PROPS.length; i++) {
    var p = PROPS[i][0], good = PROPS[i][1], camel = PROPS[i][2];
    var bad = 'nsbogus';
    var row = table.insertRow(-1);
    var results = [];

    row.insertCell(-1).innerHTML = '<code>' + p + '</code>';

    var sup = CSS.supports(p, 'inherit');
    results.push(cell(row, sup === true, String(sup)));

    var okv = CSS.supports(p, good);
    results.push(cell(row, okv === true, good + ' -> ' + okv));

    var badv = CSS.supports(p, bad);
    results.push(cell(row, badv === false, bad + ' -> ' + badv));

    var at = atSupports(p + ': ' + good);
    results.push(cell(row, at === okv, String(at)));

    /* CSSOM: setProperty parses, getPropertyValue reads back. This is the
     * half of "supported" that a page doing feature detection through the
     * style object rather than CSS.supports() actually exercises. */
    var el = document.createElement('div');
    el.style.setProperty(p, good);
    var back = el.style.getPropertyValue(p);
    results.push(cell(row, back !== '' && back !== null, back || '(empty)'));

    var el2 = document.createElement('div');
    el2.style.setProperty(p, bad);
    var back2 = el2.style.getPropertyValue(p);
    results.push(cell(row, back2 === '' || back2 === null,
                      back2 === '' ? '(empty)' : back2));

    results.push(cell(row, camel in el.style, camel));

    /* Informational, never counted: the cascade drops the value, so this is
     * expected to be empty. If it ever stops being empty the property has
     * grown a real implementation and this fixture is out of date. */
    var d = document.createElement('div');
    d.setAttribute('style', p + ': ' + good);
    document.body.appendChild(d);
    var comp = getComputedStyle(d)[camel];
    document.body.removeChild(d);
    cell(row, null, comp === undefined ? '(absent)' :
                    (comp === '' ? '(empty)' : String(comp)));

    var bad_here = false;
    for (var j = 0; j < results.length; j++) {
      if (!results[j]) { bad_here = true; }
    }

    if (bad_here) { fail++; failed.push(p); } else { pass++; }
  }

  var s = document.getElementById('summary');
  s.className = fail === 0 ? 'ok' : 'bad';
  s.textContent = fail === 0 ?
    ('PASS ' + pass + '/' + PROPS.length + ' properties') :
    ('FAIL ' + fail + ' of ' + PROPS.length + ': ' + failed.join(', '));
  console.log('newprops: pass=' + pass + ' fail=' + fail +
              (failed.length ? ' [' + failed.join(' ') + ']' : ''));
};
</script>
<div id="atsup-probe" style="display:none"></div>
'''


def camel(name):
    out = ''
    up = False

    for ch in name:
        if ch == '-':
            up = True
            continue
        out += ch.upper() if up else ch
        up = False

    return out


def main():
    rows = ',\n  '.join(
        '["%s", "%s", "%s"]' % (p['name'], p['keywords'][0], camel(p['name']))
        for p in PROPERTIES)

    with open(OUT, 'w', encoding='utf-8', newline='\n') as f:
        f.write(HEAD % ('[\n  ' + rows + '\n]'))

    print('wrote %s (%d properties)' % (OUT, len(PROPERTIES)))


if __name__ == '__main__':
    main()
