#!/usr/bin/env python3
"""A dependency-free RFC 6455 server, for exercising the port's WebSocket.

    python hosttools/wsecho.py [port]        (default 8500)

The guest reaches it at ws://10.0.2.2:<port>/. tests/wstest.html drives it.
It exists because the interesting cases are the ones a live site produces and
a browser cannot be asked to reproduce on demand: several frames in one TCP
segment, a fragmented message, a server ping, a payload over 64 KiB.

Commands arrive as text; each answers with frames the fixture then checks.

    burst:<n>:<size>   n binary messages, each `size` bytes, one write each
    batch:<n>:<size>   the same n messages, written as ONE TCP segment
    big:<size>         one binary message of `size` bytes
    frag:<parts>:<sz>  one binary message split over `parts` frames
    ping:<text>        a PING; the pong is verified and reported back
    count              how many messages the server has received so far
    bye                a clean close

Every binary payload is the byte pattern (i * 7 + 11) & 0xff, so the fixture
can verify content rather than just length.
"""
import base64
import hashlib
import socket
import struct
import sys
import threading

GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11'


def pattern(n):
    return bytes(((i * 7 + 11) & 0xff) for i in range(n))


class Conn:
    def __init__(self, sock, addr):
        self.s = sock
        self.addr = addr
        self.buf = b''
        self.received = 0
        self.pong_seen = None

    # ---- framing ----------------------------------------------------
    def frame(self, opcode, payload, fin=True):
        b0 = (0x80 if fin else 0) | opcode
        n = len(payload)
        if n < 126:
            head = struct.pack('!BB', b0, n)
        elif n < 65536:
            head = struct.pack('!BBH', b0, 126, n)
        else:
            head = struct.pack('!BBQ', b0, 127, n)
        return head + payload

    def send_frames(self, frames, one_write=False):
        blob = b''.join(frames)
        if one_write:
            self.s.sendall(blob)
        else:
            for f in frames:
                self.s.sendall(f)

    def text(self, s):
        self.s.sendall(self.frame(0x1, s.encode('utf8')))

    def binary(self, payload):
        self.s.sendall(self.frame(0x2, payload))

    # ---- reading ----------------------------------------------------
    def fill(self, n):
        while len(self.buf) < n:
            chunk = self.s.recv(65536)
            if not chunk:
                raise ConnectionError('peer went away')
            self.buf += chunk

    def read_frame(self):
        self.fill(2)
        b0, b1 = self.buf[0], self.buf[1]
        fin = bool(b0 & 0x80)
        opcode = b0 & 0x0f
        masked = bool(b1 & 0x80)
        n = b1 & 0x7f
        at = 2
        if n == 126:
            self.fill(4)
            n = struct.unpack('!H', self.buf[2:4])[0]
            at = 4
        elif n == 127:
            self.fill(10)
            n = struct.unpack('!Q', self.buf[2:10])[0]
            at = 10
        if masked:
            self.fill(at + 4)
            mask = self.buf[at:at + 4]
            at += 4
        self.fill(at + n)
        payload = bytearray(self.buf[at:at + n])
        self.buf = self.buf[at + n:]
        if masked:
            for i in range(n):
                payload[i] ^= mask[i & 3]
        return fin, opcode, bytes(payload)

    # ---- session ----------------------------------------------------
    def handshake(self):
        while b'\r\n\r\n' not in self.buf:
            chunk = self.s.recv(65536)
            if not chunk:
                return False
            self.buf += chunk
        head, self.buf = self.buf.split(b'\r\n\r\n', 1)
        lines = head.decode('latin-1').split('\r\n')
        headers = {}
        for l in lines[1:]:
            if ':' in l:
                k, v = l.split(':', 1)
                headers[k.strip().lower()] = v.strip()

        key = headers.get('sec-websocket-key', '')
        accept = base64.b64encode(
            hashlib.sha1((key + GUID).encode('ascii')).digest()).decode()

        resp = ['HTTP/1.1 101 Switching Protocols',
                'Upgrade: websocket',
                'Connection: Upgrade',
                'Sec-WebSocket-Accept: ' + accept]
        offered = headers.get('sec-websocket-protocol', '')
        if 'binary' in offered:
            resp.append('Sec-WebSocket-Protocol: binary')
        resp.append('')
        resp.append('')
        self.s.sendall('\r\n'.join(resp).encode('latin-1'))
        print('  handshake ok from %s:%d  origin=%s protocol=%r'
              % (self.addr[0], self.addr[1], headers.get('origin', '-'),
                 offered))
        return True

    def command(self, cmd):
        parts = cmd.split(':')
        what = parts[0]

        if what == 'burst' or what == 'batch':
            n, size = int(parts[1]), int(parts[2])
            frames = [self.frame(0x2, struct.pack('!H', i) + pattern(size - 2))
                      for i in range(n)]
            self.send_frames(frames, one_write=(what == 'batch'))
        elif what == 'big':
            size = int(parts[1])
            self.binary(pattern(size))
        elif what == 'frag':
            parts_n, size = int(parts[1]), int(parts[2])
            whole = pattern(parts_n * size)
            frames = []
            for i in range(parts_n):
                chunk = whole[i * size:(i + 1) * size]
                frames.append(self.frame(0x2 if i == 0 else 0x0, chunk,
                                         fin=(i == parts_n - 1)))
            self.send_frames(frames, one_write=True)
        elif what == 'ping':
            body = (parts[1] if len(parts) > 1 else 'p').encode('utf8')
            self.pong_seen = None
            self.s.sendall(self.frame(0x9, body))
            # the pong is picked up by the read loop; report on the next tick
            self._expect_pong = body
        elif what == 'count':
            self.text('count:%d' % self.received)
        elif what == 'bye':
            self.s.sendall(self.frame(0x8, struct.pack('!H', 1000) + b'bye'))
        else:
            self.text('unknown:' + cmd)

    def run(self):
        self._expect_pong = None
        if not self.handshake():
            return
        msg = b''
        msg_op = None
        while True:
            fin, opcode, payload = self.read_frame()
            if opcode == 0x8:
                print('  client closed')
                try:
                    self.s.sendall(self.frame(0x8, payload[:2]))
                except OSError:
                    pass
                return
            if opcode == 0x9:
                self.s.sendall(self.frame(0xA, payload))
                continue
            if opcode == 0xA:
                ok = (self._expect_pong is not None and
                      payload == self._expect_pong)
                print('  pong %r (expected %r) -> %s'
                      % (payload, self._expect_pong, ok))
                self._expect_pong = None
                self.text('pong:%s' % ('ok' if ok else 'bad'))
                continue
            if opcode in (0x1, 0x2):
                msg = payload
                msg_op = opcode
            elif opcode == 0x0:
                msg += payload
            if not fin:
                continue

            self.received += 1
            if msg_op == 0x1:
                cmd = msg.decode('utf8', 'replace')
                if cmd.startswith('echo:'):
                    self.text(cmd)
                else:
                    self.command(cmd)
            else:
                # binary: echo it straight back, so the page can compare
                self.binary(msg)


def serve(port):
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(('0.0.0.0', port))
    srv.listen(8)
    print('wsecho: listening on 0.0.0.0:%d (guest: ws://10.0.2.2:%d/)'
          % (port, port))
    while True:
        sock, addr = srv.accept()
        print('connection from %s:%d' % addr)

        def run(sock=sock, addr=addr):
            c = Conn(sock, addr)
            try:
                c.run()
            except Exception as e:
                print('  session ended: %s' % e)
            finally:
                try:
                    sock.close()
                except OSError:
                    pass

        threading.Thread(target=run, daemon=True).start()


serve(int(sys.argv[1]) if len(sys.argv) > 1 else 8500)
