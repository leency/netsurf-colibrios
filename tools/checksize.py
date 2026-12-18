#!/usr/bin/env python3
# Refuse to deploy a binary the ColibriOS kernel cannot load: load_file()
# (kernel core/dll.inc) fails any executable over 16 MiB, and the Run dialog
# reports it as "File not found" -- which reads as a broken image, not a size
# problem. Caught the hard way on 2026-08-26 (16778900 bytes, 1684 over).
import struct
import sys

LIMIT = 16 * 1024 * 1024

path = sys.argv[1]
d = open(path, 'rb').read()

if d[:8] != b'MENUET02':
    sys.exit('checksize: %s is not a MENUET02 flat binary' % path)

if len(d) > LIMIT:
    sys.exit('checksize: %s is %d bytes, %d OVER the kernel\'s 16 MiB '
             'load_file() limit -- it will not launch ("File not found"). '
             'Shrink it (the objcopy already strips .reloc/.edata/.idata).'
             % (path, len(d), len(d) - LIMIT))

iend = struct.unpack_from('<I', d, 0x10)[0]
print('checksize: %d bytes, %d KiB under the 16 MiB kernel limit '
      '(___iend=0x%x)' % (len(d), (LIMIT - len(d)) // 1024, iend))
