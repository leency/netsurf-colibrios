"""Raw HTTP request dumper for diagnosing NetSurf/ColibriOS POST uploads.

Listens on 0.0.0.0:8080. QEMU's user-mode network reaches the host as
10.0.2.2, so a page served to the guest can POST here and we get to see the
exact bytes that left the ColibriOS TCP stack -- which is the one thing the
in-browser log cannot tell us.

Writes each request to updump-<n>.bin and prints a summary: the announced
Content-Length against the number of body bytes that actually arrived. A short
count proves the body is being lost below our code (stack/slirp); an equal
count proves the request is complete and the fault is in what we send.

    python tools/updump.py
"""

import socket
import sys
import time

PORT = 8080
IDLE_GIVEUP = 20.0	# stop waiting for more body after this much silence


def read_request(conn):
    """Read headers, then read exactly Content-Length body bytes if we can.

    Always returns (head, announced, got, body) so the caller never has to
    guess at the shape of the result.
    """
    buf = b""
    conn.settimeout(IDLE_GIVEUP)

    while b"\r\n\r\n" not in buf:
        chunk = conn.recv(65536)
        if not chunk:
            return buf, None, 0, b""
        buf += chunk

    head, _, body = buf.partition(b"\r\n\r\n")
    announced = None
    for line in head.split(b"\r\n"):
        if line.lower().startswith(b"content-length:"):
            try:
                announced = int(line.split(b":", 1)[1].strip())
            except ValueError:
                pass

    if announced is None:
        return head, None, len(body), body

    last = time.time()
    while len(body) < announced:
        try:
            chunk = conn.recv(65536)
        except socket.timeout:
            print("    ... %.0fs of silence with %d/%d body bytes"
                  % (time.time() - last, len(body), announced))
            break
        if not chunk:
            print("    ... peer closed with %d/%d body bytes"
                  % (len(body), announced))
            break
        body += chunk
        last = time.time()

    return head, announced, len(body), body


def main():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", PORT))
    srv.listen(4)
    print("listening on 0.0.0.0:%d  (guest reaches it as http://10.0.2.2:%d/)"
          % (PORT, PORT))

    n = 0
    while True:
        conn, addr = srv.accept()
        n += 1
        print("\n=== request %d from %s:%d" % (n, addr[0], addr[1]))
        try:
            head, announced, got, body = read_request(conn)

            path = "updump-%d.bin" % n
            with open(path, "wb") as f:
                f.write(head + b"\r\n\r\n" + body)

            print(head.decode("latin-1"))
            print("--- announced Content-Length: %s" % announced)
            print("--- body bytes received:      %d" % got)
            if announced is not None:
                if got == announced:
                    print("--- VERDICT: complete request reached the host")
                else:
                    print("--- VERDICT: SHORT by %d bytes -- body lost in transit"
                          % (announced - got))
            print("--- raw request saved to %s" % path)
            sys.stdout.flush()

            reply = (b"HTTP/1.1 200 OK\r\n"
                     b"Content-Type: text/html; charset=utf-8\r\n"
                     b"Content-Length: 44\r\n"
                     b"Connection: close\r\n\r\n"
                     b"<html><body><h1>upload seen</h1></body></html>"[:44])
            conn.sendall(reply)
        except Exception as exc:		# noqa: BLE001 - diagnostic tool
            print("!!! %s" % exc)
        finally:
            conn.close()


if __name__ == "__main__":
    sys.exit(main())
