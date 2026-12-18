#!/usr/bin/env python3
"""Fixture-sweep server: run every self-checking fixture in tests/, unattended.

The guest browser has no scripting channel back to the host, so the HOST does
the driving. This serves tests/ and hands the browser one fixture after
another; the browser never has to be touched again after it is pointed at
/_run once.

  GET  /_run              -> 302 to the next pending fixture (?__c=1)
  GET  /<fixture>?__c=1   -> the fixture with a collector appended AT EOF
  POST /collect?name=X    -> the collected text lands in <out>/X.txt, and the
                             fixture then navigates back to /_run
  GET  /_status           -> one line of JSON: done / pending / current / idle

Running it:

  python tools/sweep.py 8099                     # then, in the guest:
  /hd0/1/netsurf --enable_javascript=1 http://10.0.2.2:8099/_run

Chrome runs the same sweep as a reference with no clicking at all -- open
http://127.0.0.1:<port>/_run in it and the collector chains it through
everything. Diff the two collections with tools/sweep-report.py: a fixture
that fails in both is a fixture whose expectation is wrong (counters.html
asserts a 901px column that Chrome renders at 81), and one that fails only
here is ours.

Traps this encodes -- each of them cost a run:

  * Nothing is injected into <head>: jscheck.html asserts that the first
    element of getElementsByTagName("script") has BODY for a parent.
  * The collector is appended at the END OF FILE, not before </body>:
    ifrreflow.html carries a d.write("</body>") inside a script, and cutting
    there tears that script in half.
  * Settle is 6000 ms, not 1500: newprops.html builds its table from script
    and reports 997x889 at 1500 ms against 997x1469 at 6000.
  * The queue is rebuilt from the OUTPUT DIRECTORY at startup, so a browser
    that dies mid-sweep is relaunched and simply carries on.
  * A fixture is handed out at most twice; the second miss marks it STALLED
    rather than parking the sweep for ever.

    python tools/sweep.py <port> [--settle MS] [--list file] [--out dir]

--list defaults to every fixture that reports a verdict of its own: the ones
carrying PASS/FAIL, plus the four that get their badges from fgcheck.js.
"""

import json
import os
import re
import sys
import threading
import time
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs, unquote

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.join(REPO, 'tests')

STATE = {
    'queue': [],        # fixtures not yet collected
    'attempts': {},     # fixture -> times dispatched
    'done': [],         # fixtures collected, in order
    'current': None,
    'last_change': time.time(),
    'settle': 6000,
    'out': None,
}
LOCK = threading.Lock()

# Per-fixture settle overrides (ms). Everything else gets STATE['settle'].
SETTLE = {
    'imgload.html': 9000,
    'webfont.html': 9000,
    'xhrrt.html': 9000,
    'xhrbin.html': 9000,
    'wasm.html': 12000,
    'wasmbulk.html': 12000,
    'manystyles.html': 12000,
    'sharebench.html': 12000,
    # 30 s of heartbeat plus the table it writes afterwards.
    'timerdrift.html': 45000,
    'newprops.html': 9000,
    'jscheck.html': 12000,
}

COLLECTOR = r"""
<script>
(function () {
	var NAME = "__NAME__", SETTLE = __SETTLE__;
	var errs = [];
	window.onerror = function (m, u, l) { errs.push("JSERROR " + m + " @" + l); };

	function walk(n, out) {
		if (!n) return;
		if (n.nodeType === 3) {
			var t = n.nodeValue;
			if (t && /[^\s]/.test(t)) out.push(t.replace(/\s+/g, " "));
			return;
		}
		if (n.nodeType !== 1) return;
		var tag = n.tagName ? n.tagName.toUpperCase() : "";
		if (tag === "SCRIPT" || tag === "STYLE" || tag === "NOSCRIPT") return;
		var block = /^(DIV|P|LI|TR|H1|H2|H3|H4|H5|H6|PRE|SECTION|ARTICLE|TABLE|UL|OL|DL|DT|DD|BR|HR|FIGCAPTION|FIELDSET|FORM|HEADER|FOOTER|MAIN|BLOCKQUOTE|TD|TH)$/;
		if (block.test(tag)) out.push("\n");
		for (var c = n.firstChild; c; c = c.nextSibling) walk(c, out);
		if (block.test(tag)) out.push("\n");
	}

	function text() {
		var out = [];
		try { walk(document.body, out); } catch (e) { out.push("\nWALKERROR " + e); }
		return out.join("").replace(/[ \t]+/g, " ").replace(/\n\s*\n+/g, "\n");
	}

	function next() { try { location.replace("/_run"); } catch (e) { location.href = "/_run"; } }

	function send() {
		var body = "== " + NAME + "\n== title: " + document.title + "\n" +
			   (errs.length ? errs.join("\n") + "\n" : "") + text() + "\n";
		var done = false;
		var go = function () { if (!done) { done = true; setTimeout(next, 120); } };
		try {
			var x = new XMLHttpRequest();
			x.open("POST", "/collect?name=" + encodeURIComponent(NAME), true);
			x.onreadystatechange = function () { if (x.readyState === 4) go(); };
			x.send(body);
		} catch (e) { go(); }
		setTimeout(go, 6000);
	}

	function arm() { setTimeout(send, SETTLE); }
	if (document.readyState === "complete") arm();
	else window.addEventListener("load", arm, false);
	/* A fixture that never fires load must not park the sweep. */
	setTimeout(function () { if (!window.__armed) { window.__armed = 1; send(); } },
		   SETTLE + 25000);
})();
</script>
"""


def collector_for(name):
    ms = SETTLE.get(name, STATE['settle'])
    return COLLECTOR.replace('__NAME__', name).replace('__SETTLE__', str(ms))


def safe_name(name):
    name = os.path.basename(unquote(name or 'result'))
    keep = [c for c in name if c.isalnum() or c in '-_.']
    return (''.join(keep) or 'result')[:64]


class Handler(SimpleHTTPRequestHandler):
    protocol_version = 'HTTP/1.0'

    def translate_path(self, path):
        path = urlparse(path).path
        parts = [p for p in unquote(path).split('/') if p not in ('', '.', '..')]
        return os.path.join(ROOT, *parts)

    def log_message(self, fmt, *a):
        sys.stderr.write('%s %s\n' % (time.strftime('%H:%M:%S'), fmt % a))
        sys.stderr.flush()

    # ---- dispatch --------------------------------------------------------
    def do_GET(self):
        url = urlparse(self.path)
        if url.path.rstrip('/') == '/_run':
            return self.dispatch()
        if url.path.rstrip('/') == '/_status':
            return self.status()
        if url.path.rstrip('/') == '/_done':
            return self.send_page('<h1>sweep finished</h1>')
        query = parse_qs(url.query)
        if '__c' in query and url.path.endswith(('.html', '.htm')):
            return self.send_instrumented(url.path)
        return SimpleHTTPRequestHandler.do_GET(self)

    def dispatch(self):
        with LOCK:
            nxt = None
            while STATE['queue']:
                cand = STATE['queue'][0]
                if STATE['attempts'].get(cand, 0) >= 2:
                    STATE['queue'].pop(0)
                    STATE['done'].append(cand + ' (STALLED)')
                    continue
                nxt = cand
                break
            if nxt is None:
                STATE['current'] = None
                self.send_response(302)
                self.send_header('Location', '/_done')
                self.send_header('Content-Length', '0')
                self.end_headers()
                return
            STATE['attempts'][nxt] = STATE['attempts'].get(nxt, 0) + 1
            STATE['current'] = nxt
            STATE['last_change'] = time.time()
        self.send_response(302)
        self.send_header('Location', '/' + nxt + '?__c=1')
        self.send_header('Cache-Control', 'no-store')
        self.send_header('Content-Length', '0')
        self.end_headers()

    def send_instrumented(self, path):
        fs = self.translate_path(path)
        try:
            with open(fs, 'rb') as fh:
                data = fh.read()
        except OSError:
            self.send_error(404)
            return
        name = os.path.basename(fs)
        data += collector_for(name).encode('utf-8')
        self.send_response(200)
        self.send_header('Content-Type', 'text/html; charset=utf-8')
        self.send_header('Content-Length', str(len(data)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        self.wfile.write(data)

    def send_page(self, html):
        body = ('<!DOCTYPE html><meta charset=utf-8>' + html).encode()
        self.send_response(200)
        self.send_header('Content-Type', 'text/html; charset=utf-8')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def status(self):
        with LOCK:
            body = json.dumps({
                'done': len(STATE['done']),
                'pending': len(STATE['queue']),
                'current': STATE['current'],
                'idle': round(time.time() - STATE['last_change'], 1),
                'last': STATE['done'][-1] if STATE['done'] else None,
            }).encode()
        self.send_response(200)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    # ---- collection ------------------------------------------------------
    def do_POST(self):
        url = urlparse(self.path)
        if url.path.rstrip('/') != '/collect':
            self.send_error(404)
            return
        length = int(self.headers.get('Content-Length') or 0)
        body = self.rfile.read(length) if length else b''
        name = safe_name((parse_qs(url.query).get('name') or [''])[0])
        with open(os.path.join(STATE['out'], name + '.txt'), 'wb') as fh:
            fh.write(body)
        with LOCK:
            # The queue may carry a path ("_verify/foo.html") while the POST
            # only knows the basename.
            for q in list(STATE['queue']):
                if q == name or os.path.basename(q) == name:
                    STATE['queue'].remove(q)
            STATE['done'].append(name)
            STATE['last_change'] = time.time()
            left = len(STATE['queue'])
        sys.stderr.write('COLLECT %-28s %6d bytes  (%d left)\n' % (name, len(body), left))
        sys.stderr.flush()
        self.send_response(200)
        self.send_header('Access-Control-Allow-Origin', '*')
        self.send_header('Content-Type', 'text/plain')
        self.send_header('Content-Length', '2')
        self.end_headers()
        self.wfile.write(b'ok')

    def do_OPTIONS(self):
        self.send_response(200)
        self.send_header('Access-Control-Allow-Origin', '*')
        self.send_header('Access-Control-Allow-Methods', 'POST, GET, OPTIONS')
        self.send_header('Access-Control-Allow-Headers', '*')
        self.send_header('Content-Length', '0')
        self.end_headers()


def discover():
    """Every fixture that reports a verdict of its own.

    Two of them are not one grep: flex1/flex2/grid1/grid2 carry no PASS/FAIL
    themselves -- the badges come from the shared harness in fgcheck.js --
    while fgindex.html only describes them in prose and asserts nothing.
    """
    verdict = re.compile(r'\b(PASS|FAIL)\b')
    harness = re.compile(r'src\s*=\s*["\']?fgcheck\.js')
    names = []
    for f in sorted(os.listdir(ROOT)):
        if not f.endswith(('.html', '.htm')) or f == 'fgindex.html':
            continue
        try:
            with open(os.path.join(ROOT, f), encoding='utf-8',
                      errors='replace') as fh:
                text = fh.read()
        except OSError:
            continue
        if verdict.search(text) or harness.search(text):
            names.append(f)
    return names


def main():
    port = int(sys.argv[1])
    argv = sys.argv[2:]
    listfile = None
    out = os.path.join(ROOT, '_results', 'sweep')
    i = 0
    while i < len(argv):
        if argv[i] == '--settle':
            STATE['settle'] = int(argv[i + 1]); i += 2
        elif argv[i] == '--list':
            listfile = argv[i + 1]; i += 2
        elif argv[i] == '--out':
            out = argv[i + 1]; i += 2
        else:
            i += 1
    os.makedirs(out, exist_ok=True)
    STATE['out'] = out

    if listfile:
        with open(listfile) as fh:
            names = [l.strip() for l in fh
                     if l.strip() and not l.startswith('#')]
    else:
        names = discover()
    # Resume from the output directory, not from memory: a browser that dies
    # mid-sweep is relaunched and simply carries on.
    have = set(f[:-4] for f in os.listdir(out) if f.endswith('.txt'))
    STATE['queue'] = [n for n in names if n not in have]
    STATE['done'] = sorted(have)
    sys.stderr.write('serving %s on :%d -- %d fixtures, %d already collected\n'
                     % (ROOT, port, len(names), len(have)))
    sys.stderr.flush()
    ThreadingHTTPServer(('0.0.0.0', port), Handler).serve_forever()


if __name__ == '__main__':
    main()
