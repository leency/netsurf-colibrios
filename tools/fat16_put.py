#!/usr/bin/env python3
"""Overwrite one existing root-directory file in a FAT16 image, in place.

The counterpart to fat16_grab.py. This does not allocate: it reuses the file's
current cluster chain, so the new contents must fit in the space already
allocated to it. That covers the case this exists for -- dropping a rebuilt
NETSURF into the ColibriOS image, where the binary grows by bytes, not
clusters. It refuses rather than corrupt the FAT if the data does not fit.

    fat16_put.py <img> <NAME> <src>
"""
import struct
import sys

SECTOR = 512


class Writer:
    def __init__(self, path):
        self.f = open(path, 'r+b')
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

    def put(self, off, data):
        self.f.seek(off)
        self.f.write(data)

    def clusters(self, first):
        """The file's existing chain, as a list of cluster numbers."""
        out = []
        cl = first
        while 2 <= cl < 0xFFF8:
            out.append(cl)
            cl = struct.unpack('<H', self.fat[cl * 2:cl * 2 + 2])[0]
        return out

    def find(self, want):
        """Locate a root entry, returning (dir_offset, first_cluster, size)."""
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
                return (self.root_start + i,
                        struct.unpack('<H', e[26:28])[0],
                        struct.unpack('<I', e[28:32])[0])
        return None


def main():
    img, name, src = sys.argv[1], sys.argv[2], sys.argv[3]
    data = open(src, 'rb').read()

    w = Writer(img)
    hit = w.find(name)
    if hit is None:
        print('not found: %s' % name, file=sys.stderr)
        return 1
    dir_off, first, old_size = hit

    chain = w.clusters(first)
    capacity = len(chain) * w.cluster_bytes
    if len(data) > capacity:
        print('%s needs %d bytes but its chain holds %d (%d clusters); '
              'in-place write would have to allocate'
              % (name, len(data), capacity, len(chain)), file=sys.stderr)
        return 1

    for i, cl in enumerate(chain):
        chunk = data[i * w.cluster_bytes:(i + 1) * w.cluster_bytes]
        if not chunk:
            break
        w.put(w.data_start + (cl - 2) * w.cluster_bytes, chunk)

    w.put(dir_off + 28, struct.pack('<I', len(data)))
    w.f.close()
    print('wrote %d bytes to %s (was %d)' % (len(data), name, old_size))
    return 0


sys.exit(main())
