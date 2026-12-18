#!/usr/bin/env python3
"""Summarize one TCP conversation from a QEMU filter-dump pcap (no scapy).

    python tools/pcapsum.py net.pcap [port=8090] [--all]

Picks every TCP flow whose either port equals `port` (default 8090, the
upsink fixture) and prints, per flow, a packet-by-packet timeline from the
guest's point of view: direction, relative seq/ack, payload length, flags,
advertised window -- and then the verdicts that matter for the zero-window
question: when the peer's window hit 0, whether the guest sent window probes
(1-byte segments into a 0 window) and at what spacing, retransmissions, and
every gap over 1 s with nothing on the wire. `--all` prints every packet;
the default elides runs of plain data segments.

Handles the standard libpcap format (magic a1b2c3d4 / d4c3b2a1, micro or
nanosecond variants) with Ethernet + IPv4 frames, which is what
`-object filter-dump` writes.
"""
import struct
import sys
from collections import defaultdict


def parse_pcap(path):
    with open(path, "rb") as f:
        data = f.read()
    magic = struct.unpack("<I", data[:4])[0]
    if magic == 0xA1B2C3D4:
        end, nano = "<", False
    elif magic == 0xA1B23C4D:
        end, nano = "<", True
    elif magic == 0xD4C3B2A1:
        end, nano = ">", False
    elif magic == 0x4D3CB2A1:
        end, nano = ">", True
    else:
        sys.exit("not a pcap (magic %08x)" % magic)
    linktype = struct.unpack(end + "I", data[20:24])[0]
    off = 24
    while off + 16 <= len(data):
        ts_sec, ts_frac, incl, _orig = struct.unpack(end + "IIII", data[off:off + 16])
        off += 16
        pkt = data[off:off + incl]
        off += incl
        ts = ts_sec + ts_frac / (1e9 if nano else 1e6)
        yield ts, pkt, linktype


def tcp_packets(path, port):
    for ts, pkt, linktype in parse_pcap(path):
        if linktype == 1:  # Ethernet
            if len(pkt) < 14 or pkt[12:14] != b"\x08\x00":
                continue
            ip = pkt[14:]
        elif linktype == 101:  # raw IP
            ip = pkt
        else:
            continue
        if len(ip) < 20 or ip[0] >> 4 != 4 or ip[9] != 6:
            continue
        ihl = (ip[0] & 15) * 4
        tot = struct.unpack("!H", ip[2:4])[0]
        src = ".".join(str(b) for b in ip[12:16])
        dst = ".".join(str(b) for b in ip[16:20])
        tcp = ip[ihl:tot]
        if len(tcp) < 20:
            continue
        sport, dport, seq, ack, doff_flags, win = struct.unpack("!HHIIHH", tcp[:16])
        doff = (doff_flags >> 12) * 4
        flags = doff_flags & 0x1FF
        payload = len(tcp) - doff
        if port and sport != port and dport != port:
            continue
        yield ts, src, sport, dst, dport, seq, ack, flags, win, payload


FL = [(0x02, "S"), (0x10, "A"), (0x01, "F"), (0x04, "R"), (0x08, "P"), (0x20, "U")]


def flagstr(f):
    return "".join(c for bit, c in FL if f & bit) or "-"


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    show_all = "--all" in sys.argv
    if not args:
        sys.exit(__doc__)
    path = args[0]
    port = int(args[1]) if len(args) > 1 else 8090

    flows = defaultdict(list)
    for rec in tcp_packets(path, port):
        ts, src, sport, dst, dport, *_ = rec
        # Key the flow by the client (non-`port`) side so both directions land together.
        if dport == port:
            key = (src, sport, dst, dport)
        else:
            key = (dst, dport, src, sport)
        flows[key].append(rec)

    if not flows:
        print("no TCP packets on port", port)
        return

    for key, pk in flows.items():
        csrc, csport, ssrc, ssport = key
        t0 = pk[0][0]
        print("=" * 78)
        print("flow %s:%d -> %s:%d  packets=%d  span=%.2fs" % (csrc, csport, ssrc, ssport, len(pk), pk[-1][0] - t0))
        iss = {}
        seen_seq = defaultdict(set)
        last_ts = t0
        peer_win = None
        zero_since = None
        probes = []
        retrans = []
        gaps = []
        zero_periods = []
        elided = 0
        for ts, src, sport, dst, dport, seq, ack, flags, win, payload in pk:
            out = (dport == ssport)  # guest -> sink
            d = ">" if out else "<"
            side = "guest" if out else "peer "
            if flags & 0x02 and side not in iss:
                iss[side] = seq
            rseq = (seq - iss.get(side, seq)) & 0xFFFFFFFF
            other = "peer " if out else "guest"
            rack = (ack - iss.get(other, ack)) & 0xFFFFFFFF if flags & 0x10 else 0
            gap = ts - last_ts
            if gap > 1.0:
                gaps.append((last_ts - t0, ts - t0))
            last_ts = ts
            note = ""
            if not out:
                # Peer's advertised window as the guest sees it.
                if win == 0 and zero_since is None:
                    zero_since = ts
                    note += " ZERO-WINDOW"
                elif win > 0 and zero_since is not None:
                    zero_periods.append((zero_since - t0, ts - t0))
                    zero_since = None
                    note += " window reopened"
                peer_win = win
            else:
                if payload > 0:
                    if rseq in seen_seq[side]:
                        retrans.append(ts - t0)
                        note += " RETRANS"
                    seen_seq[side].add(rseq)
                    if zero_since is not None and payload == 1:
                        probes.append(ts - t0)
                        note += " PROBE"
                    elif zero_since is not None:
                        note += " data-into-zero-window(%d)" % payload
            plain_data = out and payload > 1 and not note and flags in (0x10, 0x18)
            if show_all or not plain_data or gap > 0.2:
                if elided:
                    print("      ... %d data segments elided" % elided)
                    elided = 0
                print("%8.3f %s %s seq=%-10d ack=%-10d len=%-5d %-3s win=%-6d%s"
                      % (ts - t0, d, side, rseq, rack, payload, flagstr(flags), win, note))
            else:
                elided += 1
        if elided:
            print("      ... %d data segments elided" % elided)
        if zero_since is not None:
            zero_periods.append((zero_since - t0, pk[-1][0] - t0))
        print("-" * 78)
        tx = sum(p[9] for p in pk if p[4] == ssport)
        print("guest sent %d payload bytes in %.2fs" % (tx, pk[-1][0] - t0))
        for a, b in zero_periods:
            print("peer window was 0 from %.2fs to %.2fs (%.1fs)" % (a, b, b - a))
        if zero_periods:
            if probes:
                sp = " ".join("%.1f" % p for p in probes)
                print("guest window probes at: %s  (spacing %s)" % (sp, " ".join("%.1f" % (b - a) for a, b in zip(probes, probes[1:]))))
            else:
                print("guest sent NO window probes while the window was 0 -> persist timer not working")
        if retrans:
            print("retransmissions: %d (first at %.2fs)" % (len(retrans), retrans[0]))
        for a, b in gaps:
            print("silence %.2fs .. %.2fs (%.1fs, nothing either way)" % (a, b, b - a))
        if peer_win is not None:
            print("last peer window: %d" % peer_win)


if __name__ == "__main__":
    main()
