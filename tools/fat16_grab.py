#!/usr/bin/env python3
"""Pull one file out of a FAT16 image without slurping the whole image.

fat16_read.py reads the image into memory, which fails while QEMU is holding
a gigabyte of it. This walks the same structures with seeks instead, so the
peak cost is the extracted file rather than the 300 MB container.

    fat16_grab.py <img> <NAME> [out]
"""
import struct
import sys

SECTOR = 512


class Reader:
    def __init__(self, path):
        self.f = open(path, 'rb')
        pe = self.at(0x1BE, 16)
        base = struct.unpack('<I', pe[8:12])[0] * SECTOR
        bpb = self.at(base, 512)
        self.bps = struct.unpack('<H', bpb[11:13])[0]
        self.spc = bpb[13]
        reserved = struct.unpack('<H', bpb[14:16])[0]
        nfats = bpb[16]
        self.root_entries = struct.unpack('<H', bpb[17:19])[0]
        spf = struct.unpack('<H', bpb[22:24])[0]
        self.fat_start = base + reserved * self.bps
        self.root_start = self.fat_start + nfats * spf * self.bps
        root_sectors = (self.root_entries * 32 + self.bps - 1) // self.bps
        self.data_start = self.root_start + root_sectors * self.bps
        self.cluster_bytes = self.spc * self.bps
        self.fat = self.at(self.fat_start, spf * self.bps)

    def at(self, off, size):
        self.f.seek(off)
        return self.f.read(size)

    def chain(self, first, size):
        out = bytearray()
        cl = first
        while 2 <= cl < 0xFFF8 and len(out) < size:
            off = self.data_start + (cl - 2) * self.cluster_bytes
            out += self.at(off, self.cluster_bytes)
            cl = struct.unpack('<H', self.fat[cl * 2:cl * 2 + 2])[0]
        return bytes(out[:size])

    def find(self, want):
        raw = self.at(self.root_start, self.root_entries * 32)
        want = want.upper()
        for i in range(0, len(raw), 32):
            e = raw[i:i + 32]
            if not e or e[0] in (0x00, 0xE5):
                continue
            if e[11] & 0x0F == 0x0F or e[11] & 0x08:
                continue        # long-name fragment or volume label
            name = e[0:8].decode('latin1').rstrip()
            ext = e[8:11].decode('latin1').rstrip()
            short = (name + '.' + ext) if ext else name
            if short.upper() == want:
                cl = struct.unpack('<H', e[26:28])[0]
                size = struct.unpack('<I', e[28:32])[0]
                return cl, size
        return None


def main():
    img, name = sys.argv[1], sys.argv[2]
    out = sys.argv[3] if len(sys.argv) > 3 else None
    r = Reader(img)
    hit = r.find(name)
    if hit is None:
        print('not found: %s' % name, file=sys.stderr)
        return 1
    data = r.chain(hit[0], hit[1])
    if out:
        open(out, 'wb').write(data)
        print('wrote %d bytes to %s' % (len(data), out))
    else:
        sys.stdout.buffer.write(data)
    return 0


sys.exit(main())
