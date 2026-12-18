#!/usr/bin/env python3
"""Copy a directory out of a FAT16 image into a staging tree.

deploy.sh builds netsurf311.img from scratch out of deploy/, so everything
the guest wrote into the previous image is gone the moment it runs.  For
res/ and test/ that is the point.  For profile/ it is not: that is where
localStorage lives, so every deploy silently logged the browser out of every
site it had a session with -- and web.telegram.org keeps the client it
chose (the `kz_version` key) there too, so losing it also moved the browser
from the /a client to /k, which looks exactly like the browser breaking.

Reads only, and says so and exits 0 when there is nothing to carry: a first
deploy, or an image the host cannot open because QEMU is holding it.

    python tools/fat16_carry.py <image> <staging-dir> <dir> [<dir> ...]
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from fat16_read import FAT16, read_img


def carry(fs, stage, name):
    node = fs.find(name)

    if node is None or not node[1]:
        return 0

    entries = fs.parse_dir(fs.read_chain(node[2]))
    out = os.path.join(stage, name)
    n = 0

    for (nm, isdir, first, size) in entries:
        if isdir or nm in ('.', '..'):
            continue
        data = fs.read_chain(first, size)
        os.makedirs(out, exist_ok=True)
        with open(os.path.join(out, nm), 'wb') as f:
            f.write(data)
        n += 1

    return n


def main():
    if len(sys.argv) < 4:
        sys.stderr.write(__doc__)
        return 2

    img, stage, names = sys.argv[1], sys.argv[2], sys.argv[3:]

    if not os.path.exists(img):
        print('carry: no previous image, nothing to keep')
        return 0

    try:
        fs = FAT16(read_img(img))
    except (OSError, ValueError) as e:
        print('carry: cannot read %s (%s); the guest data in it is NOT '
              'being kept' % (img, e))
        return 0

    for name in names:
        n = carry(fs, stage, name)
        print('carry: %s/ %d file(s)' % (name, n))

    return 0


if __name__ == '__main__':
    sys.exit(main())
