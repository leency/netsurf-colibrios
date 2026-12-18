#!/usr/bin/env python3
# Minimal FAT16 reader for images built by fheroes2-port/tools/build_fat16.py
# (MBR + one FAT16 partition at LBA 2048, VFAT LFN). Lists a directory or dumps a file.
#   fat16_read.py <img> ls [DIR]           -> list directory (default root)
#   fat16_read.py <img> cat <PATH> [out]   -> dump file to stdout or <out>
import sys, struct

SECTOR = 512

def read_img(path):
    return open(path, 'rb').read()

class FAT16:
    def __init__(self, data):
        self.d = data
        # MBR partition 1 entry at 0x1BE
        pe = data[0x1BE:0x1BE+16]
        self.part_lba = struct.unpack('<I', pe[8:12])[0]
        base = self.part_lba * SECTOR
        bpb = data[base:base+512]
        self.bytes_per_sec = struct.unpack('<H', bpb[11:13])[0]
        self.spc = bpb[13]
        self.reserved = struct.unpack('<H', bpb[14:16])[0]
        self.num_fats = bpb[16]
        self.root_entries = struct.unpack('<H', bpb[17:19])[0]
        self.sec_per_fat = struct.unpack('<H', bpb[22:24])[0]
        self.base = base
        self.fat_start = base + self.reserved * self.bytes_per_sec
        self.root_start = self.fat_start + self.num_fats * self.sec_per_fat * self.bytes_per_sec
        self.root_sectors = (self.root_entries * 32 + self.bytes_per_sec - 1) // self.bytes_per_sec
        self.data_start = self.root_start + self.root_sectors * self.bytes_per_sec
        self.cluster_bytes = self.spc * self.bytes_per_sec
        # FAT
        self.fat = self.d[self.fat_start:self.fat_start + self.sec_per_fat*self.bytes_per_sec]

    def fat_next(self, cl):
        v = struct.unpack('<H', self.fat[cl*2:cl*2+2])[0]
        return v

    def cluster_offset(self, cl):
        return self.data_start + (cl - 2) * self.cluster_bytes

    def read_chain(self, first_cl, size=None):
        out = b''
        cl = first_cl
        while cl >= 2 and cl < 0xFFF8:
            off = self.cluster_offset(cl)
            out += self.d[off:off+self.cluster_bytes]
            cl = self.fat_next(cl)
        if size is not None:
            out = out[:size]
        return out

    def parse_dir(self, entries_bytes):
        out = []
        lfn = ''
        i = 0
        while i < len(entries_bytes):
            e = entries_bytes[i:i+32]
            if len(e) < 32: break
            if e[0] == 0x00: break
            if e[0] == 0xE5: i += 32; lfn=''; continue
            attr = e[11]
            if attr == 0x0F:  # LFN
                # collect
                chars = e[1:11] + e[14:26] + e[28:32]
                s = ''
                for j in range(0, len(chars), 2):
                    c = chars[j] | (chars[j+1]<<8)
                    if c in (0x0000, 0xFFFF): break
                    s += chr(c)
                lfn = s + lfn
                i += 32; continue
            # short entry
            name = e[0:8].decode('latin1').rstrip()
            ext = e[8:11].decode('latin1').rstrip()
            sname = name + ('.'+ext if ext else '')
            fst = struct.unpack('<H', e[26:28])[0]
            size = struct.unpack('<I', e[28:32])[0]
            is_dir = bool(attr & 0x10)
            out.append((lfn if lfn else sname, is_dir, fst, size))
            lfn = ''
            i += 32
        return out

    def root(self):
        rb = self.d[self.root_start:self.root_start + self.root_sectors*self.bytes_per_sec]
        return self.parse_dir(rb)

    def find(self, path):
        parts = [p for p in path.replace('\\','/').split('/') if p]
        entries = self.root()
        node = None
        for idx, p in enumerate(parts):
            match = None
            for (nm, isd, fst, sz) in entries:
                if nm.lower() == p.lower():
                    match = (nm, isd, fst, sz); break
            if match is None:
                return None
            node = match
            if match[1]:  # dir
                entries = self.parse_dir(self.read_chain(match[2]))
        return node

def main():
    img = sys.argv[1]; cmd = sys.argv[2]
    fs = FAT16(read_img(img))
    if cmd == 'ls':
        path = sys.argv[3] if len(sys.argv) > 3 else ''
        if path:
            node = fs.find(path)
            if not node or not node[1]:
                print("not a dir:", path); return
            entries = fs.parse_dir(fs.read_chain(node[2]))
        else:
            entries = fs.root()
        for (nm, isd, fst, sz) in entries:
            print(("DIR  " if isd else "FILE ") + f"{sz:>10}  {nm}")
    elif cmd == 'cat':
        path = sys.argv[3]
        node = fs.find(path)
        if not node or node[1]:
            print("not a file:", path); return
        data = fs.read_chain(node[2], node[3])
        if len(sys.argv) > 4:
            open(sys.argv[4], 'wb').write(data)
            print(f"wrote {len(data)} bytes to {sys.argv[4]}")
        else:
            sys.stdout.buffer.write(data)

if __name__ == '__main__':
    main()
