"""Serve tests/ to the guest browser and collect one verdict per fixture.

The guest has no scripting channel back to the host, so the host drives.
`/_run` hands out the next fixture and redirects to it; a dispatched fixture
is served with a collector appended at the very END OF FILE, which waits for
`load` plus a settle delay, POSTs `document.title` and the page's text to
`/collect`, and goes back to `/_run`. `/_status` says how far it has got, so
a watcher can tell "finished" from "the browser died on this one".

Two rules learned the hard way:

  * Inject NOTHING into <head>. jscheck.html asserts that the first element
    of getElementsByTagName("script") has BODY for a parent, and an error
    trap up there fails that check in both engines.
  * Append at the END OF FILE, not before the last </body>: ifrreflow.html
    carries a d.write("</body>") inside a script, and cutting there tears
    that script in half.

Resume comes from the output directory rather than memory, so a browser that
crashes mid-sweep can be relaunched and simply carries on.

FIXTURE MARKERS. A fixture that an unattended sweep cannot grade says so
itself, in its <head>:

    <meta name="ns-sweep" content="manual">     needs a human, or a server
    <meta name="ns-sweep" content="helper">     not a test at all: the other
                                                half of a frame, a link index
    <meta name="ns-sweep" content="visual">     graded by looking at it
    <meta name="ns-sweep" content="measure">    reports numbers, not a verdict
    <meta name="ns-sweep" content="slow:35000"> verdict lands after N ms

manual/visual/measure/helper are left out of the queue; slow:N gets its own
settle.
Without this the six such fixtures came back as "no verdict" every run, which
reads exactly like a fixture that broke.

    python sweepsrv.py <port> <tests-dir> <out-dir> <settle-ms> [list-file]
"""
import http.server
import os
import posixpath
import re
import sys
import urllib.parse

PORT = int(sys.argv[1])
ROOT = os.path.abspath(sys.argv[2])
OUT = os.path.abspath(sys.argv[3])
SETTLE = int(sys.argv[4])
LIST = sys.argv[5] if len(sys.argv) > 5 else None

os.makedirs(OUT, exist_ok=True)

MARKER = re.compile(
    r'<meta\s+name=["\']ns-sweep["\']\s+content=["\']([^"\']+)["\']', re.I)
SKIP = ("manual", "visual", "measure", "helper")


def marker(path):
    """The fixture's own ns-sweep hint, or None. Only the head is scanned."""
    try:
        with open(path, "rb") as f:
            head = f.read(4096).decode("utf-8", "replace")
    except OSError:
        return None
    m = MARKER.search(head)
    return m.group(1).strip().lower() if m else None


def settle_for(path):
    m = marker(path)
    if m and m.startswith("slow:"):
        try:
            return int(m.split(":", 1)[1])
        except ValueError:
            pass
    return SETTLE


if LIST:
    NAMES = [l.strip() for l in open(LIST) if l.strip()]
else:
    NAMES = sorted(f for f in os.listdir(ROOT) if f.endswith(".html"))

QUEUE, SKIPPED = [], []
for n in NAMES:
    if marker(os.path.join(ROOT, n)) in SKIP:
        SKIPPED.append(n)
    else:
        QUEUE.append(n)

COLLECTOR = """
<script>
(function () {
  var SETTLE = %d;
  function textOf(n, out, depth) {
    if (depth > 40) return;
    for (var c = n.firstChild; c; c = c.nextSibling) {
      if (c.nodeType === 3) {
        var t = c.nodeValue.replace(/\\s+/g, ' ').trim();
        if (t) out.push(t);
      } else if (c.nodeType === 1) {
        var tag = c.tagName.toLowerCase();
        if (tag !== 'script' && tag !== 'style') textOf(c, out, depth + 1);
      }
    }
  }
  function send() {
    var out = [];
    try { textOf(document.body || document.documentElement, out, 0); }
    catch (e) { out.push('COLLECTOR-ERROR ' + e); }
    var body = 'TITLE: ' + (document.title || '') + '\\n' + out.join('\\n');
    try {
      var x = new XMLHttpRequest();
      x.open('POST', '/collect?name=' + encodeURIComponent(%s), true);
      x.onreadystatechange = function () {
        if (x.readyState === 4) location.href = '/_run';
      };
      x.send(body);
    } catch (e) { location.href = '/_run'; }
  }
  if (document.readyState === 'complete') setTimeout(send, SETTLE);
  else window.addEventListener('load', function () { setTimeout(send, SETTLE); });
})();
</script>
"""

TYPES = ((".js", "application/javascript"), (".mjs", "application/javascript"),
         (".css", "text/css"), (".json", "application/json"),
         (".png", "image/png"), (".jpg", "image/jpeg"),
         (".gif", "image/gif"), (".svg", "image/svg+xml"),
         (".ttf", "font/ttf"), (".woff2", "font/woff2"),
         (".wasm", "application/wasm"), (".txt", "text/plain"))


def done_set():
    return set(f[:-4] for f in os.listdir(OUT) if f.endswith(".txt"))


class H(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, *a):
        pass

    def _send(self, code, body, ctype="text/html"):
        if isinstance(body, str):
            body = body.encode("utf-8", "replace")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        try:
            self.wfile.write(body)
        except Exception:
            pass

    def do_GET(self):
        path = urllib.parse.urlparse(self.path).path
        if path == "/_run":
            done = done_set()
            todo = [f for f in QUEUE if f[:-5] not in done]
            if not todo:
                self._send(200, "<title>SWEEP DONE</title>all done")
                return
            self.send_response(302)
            self.send_header("Location", "/" + todo[0] + "?_c=1")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if path == "/_status":
            done = done_set()
            left = [f for f in QUEUE if f[:-5] not in done]
            self._send(200, "queue=%d done=%d left=%d skipped=%d\n" %
                       (len(QUEUE), len(done), len(left), len(SKIPPED)),
                       "text/plain")
            return

        rel = posixpath.normpath(urllib.parse.unquote(path)).lstrip("/\\")
        full = os.path.join(ROOT, rel.replace("/", os.sep))
        if os.path.isdir(full):
            full = os.path.join(full, "index.html")
        if not os.path.isfile(full):
            self._send(404, "not found")
            return

        data = open(full, "rb").read()
        ctype = "text/html"
        for ext, t in TYPES:
            if full.lower().endswith(ext):
                ctype = t
                break
        if "_c=1" in (urllib.parse.urlparse(self.path).query or ""):
            name = os.path.basename(full)[:-5]
            data += (COLLECTOR % (settle_for(full),
                                  '"%s"' % name)).encode("utf-8")
        self._send(200, data, ctype)

    def do_POST(self):
        q = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
        name = (q.get("name") or ["unnamed"])[0]
        n = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(n) if n else b""
        safe = "".join(c for c in name if c.isalnum() or c in "-_.")
        with open(os.path.join(OUT, safe + ".txt"), "wb") as f:
            f.write(body)
        self._send(200, "ok", "text/plain")


if __name__ == "__main__":
    print("serving %s on %d, out=%s, settle=%dms" % (ROOT, PORT, OUT, SETTLE),
          flush=True)
    print("%d fixtures queued, %d left out by their own marker: %s" %
          (len(QUEUE), len(SKIPPED), " ".join(SKIPPED) or "-"), flush=True)
    http.server.ThreadingHTTPServer(("0.0.0.0", PORT), H).serve_forever()
