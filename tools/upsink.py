#!/usr/bin/env python3
"""Host-side upload sink that stalls mid-body: a zero-window fixture.

    python tools/upsink.py [port=8090] [stall_after_bytes=1048576] [stall_s=12]

Accepts a POST on /sink, reads `stall_after_bytes`, then STOPS READING for
`stall_s` seconds (the host socket buffer fills, slirp's send() blocks, slirp
buffers and advertises a shrinking/zero window to the guest), then drains the
rest and answers with a JSON timing summary. Pair with tests/upstall.html in
the guest and run-netsurf311.bat pcap: the pcap shows whether the guest sends
window probes while the window is 0 and how fast it resumes once it reopens.

Prints one line per phase with wall-clock stamps so the host side of the
timeline can be lined up with NSDBG.TXT.
"""
import json
import socket
import sys
import time

port = int(sys.argv[1]) if len(sys.argv) > 1 else 8090
stall_after = int(sys.argv[2]) if len(sys.argv) > 2 else 1048576
stall_s = float(sys.argv[3]) if len(sys.argv) > 3 else 12.0

srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
# A small receive buffer makes the stall bite quickly and deterministically:
# the sender is blocked as soon as ~64 KB sit unread here.
srv.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
srv.bind(("0.0.0.0", port))
srv.listen(5)
print(f"upsink: listening on :{port}, stall after {stall_after} B for {stall_s}s", flush=True)


def handle(c, addr):
    t0 = time.time()
    c.settimeout(120)
    buf = b""
    while b"\r\n\r\n" not in buf:
        d = c.recv(65536)
        if not d:
            print("upsink: EOF before headers", flush=True)
            return
        buf += d
    head, body = buf.split(b"\r\n\r\n", 1)
    lines = head.decode("latin1").split("\r\n")
    if lines[0].split(" ", 1)[0].upper() == "OPTIONS":
        # The blob is application/octet-stream, so the guest preflights first;
        # without these headers the preflight fails and the POST never happens.
        print(f"upsink: {lines[0]} (CORS preflight) from {addr[0]}:{addr[1]}", flush=True)
        c.sendall(b"HTTP/1.1 204 No Content\r\n"
                  b"Access-Control-Allow-Origin: *\r\n"
                  b"Access-Control-Allow-Methods: POST, OPTIONS\r\n"
                  b"Access-Control-Allow-Headers: content-type\r\n"
                  b"Access-Control-Max-Age: 600\r\n"
                  b"Content-Length: 0\r\nConnection: close\r\n\r\n")
        return
    clen = 0
    for ln in lines[1:]:
        k, _, v = ln.partition(":")
        if k.strip().lower() == "content-length":
            clen = int(v.strip())
    print(f"upsink: {lines[0]} len={clen} from {addr[0]}:{addr[1]} t=0.00", flush=True)
    got = len(body)
    stalled = False
    t_stall = t_resume = None
    while got < clen:
        if not stalled and got >= stall_after:
            t_stall = time.time()
            print(f"upsink: read {got} B, NOT READING for {stall_s}s t={t_stall - t0:.2f}", flush=True)
            time.sleep(stall_s)
            t_resume = time.time()
            print(f"upsink: reading again t={t_resume - t0:.2f}", flush=True)
            stalled = True
        d = c.recv(1 << 20)
        if not d:
            print(f"upsink: EOF at {got}/{clen} t={time.time() - t0:.2f}", flush=True)
            return
        got += len(d)
    t1 = time.time()
    resume_rate = 0.0
    if t_resume is not None and t1 > t_resume:
        resume_rate = (clen - stall_after) / (t1 - t_resume) / 1e6 * 8
    summary = {
        "bytes": got,
        "total_s": round(t1 - t0, 2),
        "stall_at_s": round(t_stall - t0, 2) if t_stall else None,
        "resume_at_s": round(t_resume - t0, 2) if t_resume else None,
        "after_resume_mbps": round(resume_rate, 2),
    }
    print("upsink: done " + json.dumps(summary), flush=True)
    resp = json.dumps(summary).encode()
    c.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
              b"Access-Control-Allow-Origin: *\r\nConnection: close\r\n"
              b"Content-Length: " + str(len(resp)).encode() + b"\r\n\r\n" + resp)


while True:
    c, addr = srv.accept()
    try:
        handle(c, addr)
    except Exception as e:  # noqa: BLE001
        print(f"upsink: error {e!r}", flush=True)
    finally:
        try:
            c.close()
        except OSError:
            pass
