#!/usr/bin/env python3
"""Static server for tests/ that also accepts result uploads.

`python -m http.server` is enough to load a fixture, but not to get its
*results* back out: a page can compute them and has nowhere to put them.
Reading them off a screenshot works for a score, not for 6419 individual
tests, and the guest browser has no other channel to the host.

POST anything to /collect (optionally /collect?name=foo) and the body lands
in tests/_results/<name>.txt. The guest reaches the host at 10.0.2.2, so
NetSurf on ColibriOS uploads through the same URL Chrome does.

  python tools/testsrv.py [port] [--dir tests]
"""

import os
import sys
import time
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs, unquote

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tests')
OUTDIR = None


def safe_name(name):
    """Keep uploads inside _results/ whatever the client asks for."""
    name = os.path.basename(unquote(name or 'result'))
    keep = [c for c in name if c.isalnum() or c in '-_.']
    return (''.join(keep) or 'result')[:64]


class Handler(SimpleHTTPRequestHandler):
    def do_POST(self):
        url = urlparse(self.path)
        if url.path.rstrip('/') != '/collect':
            self.send_error(404)
            return

        length = int(self.headers.get('Content-Length') or 0)
        body = self.rfile.read(length) if length else b''

        name = safe_name((parse_qs(url.query).get('name') or [''])[0])
        path = os.path.join(OUTDIR, name + '.txt')
        with open(path, 'wb') as fh:
            fh.write(body)

        sys.stderr.write('COLLECT %s <- %d bytes\n' % (path, len(body)))
        sys.stderr.flush()

        self.send_response(200)
        # The guest may post from a different origin (file:// or the image
        # root), and a rejected preflight would lose the results silently.
        self.send_header('Access-Control-Allow-Origin', '*')
        self.send_header('Content-Type', 'text/plain')
        self.send_header('Content-Length', '2')
        self.end_headers()
        self.wfile.write(b'ok')

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header('Access-Control-Allow-Origin', '*')
        self.send_header('Access-Control-Allow-Methods', 'POST, GET, OPTIONS')
        self.send_header('Access-Control-Allow-Headers', '*')
        self.end_headers()

    def end_headers(self):
        # Fixtures are edited between runs; a cached tests.js would score the
        # previous edit.
        self.send_header('Cache-Control', 'no-store')
        super().end_headers()

    def log_message(self, fmt, *args):
        pass


def main():
    global OUTDIR

    port = 12161
    root = ROOT
    argv = sys.argv[1:]
    while argv:
        a = argv.pop(0)
        if a == '--dir':
            root = argv.pop(0)
        else:
            port = int(a)

    root = os.path.abspath(root)
    OUTDIR = os.path.join(root, '_results')
    os.makedirs(OUTDIR, exist_ok=True)

    os.chdir(root)
    srv = ThreadingHTTPServer(('0.0.0.0', port), Handler)
    sys.stderr.write('serving %s on http://0.0.0.0:%d  (POST /collect)\n'
                     % (root, port))
    sys.stderr.flush()
    srv.serve_forever()


if __name__ == '__main__':
    main()
