"""Make the two probe images the imported macsurf pages need.

The pages were written against macintoshgarden.org's theme and reference
`/themes/custom/platinum/images/...` and `/favicon-96x96.png` by absolute
path, so on any other server they render as empty boxes -- which reads as a
background bug rather than a missing file. These replacements live next to the
pages and are referenced relatively, so the probes finally match the claim in
their own README: no asset that needs the network.

Both are deliberately ASYMMETRIC in both axes, with a marked top-left corner:
the probes they serve are about position, origin, repeat, size and crop, and a
symmetric tile cannot show any of those going wrong.
"""
import os

from PIL import Image, ImageDraw

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'img')
os.makedirs(OUT, exist_ok=True)


def logo():
    """96x48 -- wider than tall, four unequal quadrants, arrow pointing right."""
    im = Image.new('RGB', (96, 48), (255, 255, 255))
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, 47, 23], fill=(204, 0, 0))        # TL red
    d.rectangle([48, 0, 95, 23], fill=(0, 102, 204))     # TR blue
    d.rectangle([0, 24, 47, 47], fill=(255, 204, 0))     # BL yellow
    d.rectangle([48, 24, 95, 47], fill=(0, 136, 68))     # BR green
    d.polygon([(20, 18), (20, 30), (70, 24)], fill=(0, 0, 0))
    d.rectangle([0, 0, 95, 47], outline=(0, 0, 0))
    d.rectangle([0, 0, 7, 7], fill=(0, 0, 0))            # top-left marker
    im.save(os.path.join(OUT, 'logo.png'))


def favicon():
    """32x32 tile -- one black corner, one diagonal, so repeat is countable."""
    im = Image.new('RGB', (32, 32), (238, 238, 238))
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, 31, 31], outline=(85, 85, 85))
    d.rectangle([0, 0, 9, 9], fill=(204, 0, 0))          # top-left marker
    d.line([(0, 31), (31, 0)], fill=(0, 102, 204), width=2)
    im.save(os.path.join(OUT, 'favicon-32.png'))


logo()
favicon()
print('wrote', OUT)
